/**
 * @file    gpu/render/spirv_adapt.cpp
 */
#include "renut_engine/gpu/render/spirv_adapt.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace renut::gpu {

namespace {

constexpr uint32_t kMagic = 0x07230203;
constexpr size_t kHeaderWords = 5;

enum Op : uint32_t {
  kName = 5,
  kExtension = 10,
  kEntryPoint = 15,
  kCapability = 17,
  kTypeBool = 20,
  kTypeInt = 21,
  kTypeVector = 23,
  kTypeArray = 28,
  kTypeRuntimeArray = 29,
  kTypeStruct = 30,
  kTypePointer = 32,
  kConstant = 43,
  kFunction = 54,
  kVariable = 59,
  kStore = 62,
  kDecorate = 71,
  kCompositeConstruct = 80,
  kUConvert = 113,
  kBitcast = 124,
  kIAdd = 128,
  kSelect = 169,
  kULessThan = 176,
  kShiftLeftLogical = 196,
  kBitwiseOr = 197,
  kBitwiseAnd = 199,
};
enum Capability : uint32_t {
  kInt64 = 11,
  kSampledImageArrayDynamicIndexing = 29,
  kShaderNonUniform = 5301,
  kRuntimeDescriptorArray = 5302,
  kSampledImageArrayNonUniformIndexing = 5307,
};
enum Decoration : uint32_t { kLocation = 30, kBinding = 33, kDescriptorSet = 34, kNonUniform = 5300 };
constexpr uint32_t kVertexModel = 0, kFragmentModel = 4;
constexpr uint32_t kInputStorage = 1, kOutputStorage = 3;

// A 64-bit value as two 32-bit ones (ids; 0: the half is known to be 0), or a constant.
struct Pair {
  uint32_t lo = 0, hi = 0;
  bool constant = false;
  uint64_t value = 0;
};

class Adapter {
public:
  Adapter(const std::vector<uint32_t> &in, const SpirvTarget &target) : in_(in), target_(target) {}

  uint32_t inputs() const { return inputs_; }

  bool Run(std::vector<uint32_t> &out, std::string *why) {
    if (in_.size() < kHeaderWords || in_[0] != kMagic)
      return Fail(why, "not a SPIR-V module");
    bound_ = in_[3];
    if (!Survey(why))
      return false;
    out_.reserve(in_.size() + in_.size() / 8);
    out_.assign(in_.begin(), in_.begin() + kHeaderWords);
    for (size_t i = kHeaderWords; i < in_.size(); i += in_[i] >> 16) {
      if (!Rewrite(i, why))
        return false;
    }
    out_[3] = bound_;
    out.swap(out_);
    return true;
  }

private:
  static bool Fail(std::string *why, const char *what) {
    if (why)
      *why = what;
    return false;
  }

  uint32_t NewId() { return bound_++; }

  void Emit(uint32_t op, std::initializer_list<uint32_t> operands) {
    out_.push_back(uint32_t(operands.size() + 1) << 16 | op);
    out_.insert(out_.end(), operands.begin(), operands.end());
  }

  void Copy(size_t at) { out_.insert(out_.end(), in_.begin() + at, in_.begin() + at + (in_[at] >> 16)); }

  bool Wide(uint32_t id) const { return pairs_.contains(id); }

  // Whether an instruction other than a decoration names an output that goes. A literal can have its number: the names
  // and the instructions of a function that could take a pointer are looked at, where they have one.
  bool Unread(const uint32_t *w, uint32_t length) const {
    switch (w[0] & 0xFFFF) {
    case kName:
    case kStore:
      return unread_.contains(w[1]);
    case kVariable:
      return unread_.contains(w[2]);
    case 57:  // OpFunctionCall
      for (uint32_t k = 4; k < length; ++k)
        if (unread_.contains(w[k]))
          return true;
      return false;
    case 61: case 65: case 66: case 83:  // OpLoad, OpAccessChain, OpInBoundsAccessChain, OpCopyObject
      return unread_.contains(w[3]);
    case 63:  // OpCopyMemory
      return unread_.contains(w[1]) || unread_.contains(w[2]);
    default:
      return false;
    }
  }

  // What the module declares: the ids the rewrite needs, and whether it needs one.
  bool Survey(std::string *why) {
    bool functions = false, vertex = false, fragment = false;
    std::unordered_set<uint32_t> runtime_arrays;
    std::unordered_map<uint32_t, uint32_t> pointees;  // pointer type -> what it points to
    std::unordered_map<uint32_t, uint32_t> variables;  // variable -> its pointer type
    std::unordered_map<uint32_t, uint32_t> locations;  // variable -> its location (inputs and outputs)
    std::vector<uint32_t> input_variables, output_variables;
    for (size_t i = kHeaderWords; i < in_.size();) {
      const uint32_t length = in_[i] >> 16, op = in_[i] & 0xFFFF;
      if (length == 0 || i + length > in_.size())
        return Fail(why, "a broken instruction");
      const uint32_t *w = &in_[i];
      switch (op) {
      case kEntryPoint:
        vertex = w[1] == kVertexModel;
        fragment = w[1] == kFragmentModel;
        break;
      case kDecorate:
        if (length >= 4 && w[2] == kLocation)
          locations[w[1]] = w[3];
        if (length >= 4 && w[2] == kDescriptorSet) {
          if (target_.places && w[3] >= target_.place_count)
            return Fail(why, "a descriptor set with no place");
          sets_[w[1]] = w[3];
        } else if (length >= 4 && w[2] == kBinding && w[3] != 0 && target_.places) {
          return Fail(why, "a binding other than 0");
        }
        break;
      case kTypeInt:
        if (w[2] == 32 && w[3] == 0)
          uint_ = w[1];
        else if (w[2] == 64)
          wide_types_.insert(w[1]);
        break;
      case kTypeBool:
        bool_ = w[1];
        break;
      case kTypeVector:
        if (w[3] == 2 && uint_ && w[2] == uint_)
          uint2_ = w[1];
        else if (wide_types_.contains(w[2]) && !target_.int64)
          return Fail(why, "a vector of 64-bit integers");
        break;
      case kTypeRuntimeArray:
        runtime_arrays.insert(w[1]);
        break;
      case kTypePointer:
        pointees[w[1]] = w[3];
        break;
      case kVariable:
        variables[w[2]] = w[1];
        if (w[3] == kInputStorage)
          input_variables.push_back(w[2]);
        else if (w[3] == kOutputStorage)
          output_variables.push_back(w[2]);
        break;
      case kFunction:
        functions = true;
        break;
      default:
        break;
      }
      // the names and decorations of the values that go: they come first in the module
      if (functions && !target_.int64 && length >= 3 && wide_types_.contains(w[1]) && op != kFunction)
        wide_values_.insert(w[2]);
      i += length;
    }
    if (!uint_)
      uint_ = NewId();  // declared where the first rewrite needs it
    if (target_.bounded) {
      for (const auto &[variable, set] : sets_) {
        const auto type = variables.find(variable);
        const auto array = type == variables.end() ? pointees.end() : pointees.find(type->second);
        if (array == pointees.end() || !runtime_arrays.contains(array->second))
          continue;  // a buffer, not an array of descriptors
        const uint32_t count = target_.places ? target_.places[set].count : 0;
        uint32_t &size = array_sizes_[array->second];
        if (!count || (size && size != count))
          return Fail(why, "an unbounded array with no size");
        size = count;
      }
    }
    if (vertex || fragment) {
      for (uint32_t variable : input_variables) {
        const auto it = locations.find(variable);
        if (it == locations.end())
          continue;  // a built-in (the vertex index)
        if (it->second >= 32 || (inputs_ >> it->second) & 1u)
          return Fail(why, "an input's location");
        inputs_ |= 1u << it->second;
      }
      if (vertex ? target_.compact_inputs : target_.compact_outputs) {
        for (uint32_t variable : input_variables)
          if (const auto it = locations.find(variable); it != locations.end())
            places_[variable] = InputLocation(inputs_, it->second);
      }
    }
    if (vertex && target_.compact_outputs) {
      for (uint32_t variable : output_variables) {
        const auto it = locations.find(variable);
        if (it == locations.end())
          continue;  // the position
        if (it->second >= 32)
          return Fail(why, "an output's location");
        if ((target_.outputs >> it->second) & 1u)
          places_[variable] = InputLocation(target_.outputs, it->second);
        else
          unread_.insert(variable);
      }
    }
    return true;
  }

  void EmitUint() {
    if (!uint_done_)
      Emit(kTypeInt, {uint_, 32, 0});
    uint_done_ = true;
  }

  // The types and constants the function bodies need, before the first function.
  void EmitGlobals() {
    if (globals_done_)
      return;
    globals_done_ = true;
    if (target_.int64 || wide_types_.empty())
      return;
    EmitUint();
    if (!bool_)
      Emit(kTypeBool, {bool_ = NewId()});
    if (!uint2_)
      Emit(kTypeVector, {uint2_ = NewId(), uint_, 2});
    Emit(kConstant, {uint_, zero_ = NewId(), 0});
    Emit(kConstant, {uint_, one_ = NewId(), 1});
  }

  uint32_t Half(uint32_t id) const { return id ? id : zero_; }

  // One 32-bit half of a pair, by value when it is a constant.
  uint32_t Lo(const Pair &p) { return p.constant ? Constant(uint32_t(p.value)) : p.lo; }
  uint32_t Hi(const Pair &p) { return p.constant ? Constant(uint32_t(p.value >> 32)) : p.hi; }
  // Only 0 can be asked for: other constants stand as shift counts.
  uint32_t Constant(uint32_t value) {
    if (value != 0)
      bad_constant_ = true;
    return 0;
  }

  bool Rewrite(size_t at, std::string *why) {
    const uint32_t *w = &in_[at];
    const uint32_t length = w[0] >> 16, op = w[0] & 0xFFFF;
    const bool narrow = !target_.int64 && !wide_types_.empty();
    if (!unread_.empty() && op != kDecorate && op != kEntryPoint && Unread(w, length)) {
      if (op == kName || op == kVariable || op == kStore)
        return true;
      return Fail(why, "an output nothing reads used for something else");
    }
    switch (op) {
    case kEntryPoint:
      if (!unread_.empty()) {
        // the model, the function, its name (up to the word with the final 0), then the variables
        uint32_t k = 3;
        while (k < length && (w[k] >> 24) != 0)
          ++k;
        const size_t start = out_.size();
        out_.insert(out_.end(), w, w + std::min(k + 1, length));
        for (++k; k < length; ++k)
          if (!unread_.contains(w[k]))
            out_.push_back(w[k]);
        out_[start] = uint32_t(out_.size() - start) << 16 | op;
        return true;
      }
      break;
    case kCapability:
      if (w[1] == kInt64 && !target_.int64)
        return true;
      if (target_.bounded && (w[1] == kShaderNonUniform || w[1] == kSampledImageArrayNonUniformIndexing))
        return true;
      if (w[1] == kRuntimeDescriptorArray && target_.bounded) {
        if (!array_sizes_.empty())
          Emit(kCapability, {kSampledImageArrayDynamicIndexing});
        return true;
      }
      break;
    case kExtension:
      if (target_.bounded &&
          std::strncmp(reinterpret_cast<const char *>(w + 1), "SPV_EXT_descriptor_indexing", (length - 1) * 4) == 0)
        return true;
      break;
    case kName:
      if (narrow && (wide_types_.contains(w[1]) || wide_values_.contains(w[1])))
        return true;
      break;
    case kDecorate:
      if (unread_.contains(w[1]) || (narrow && wide_values_.contains(w[1])))
        return true;
      if (target_.bounded && w[2] == kNonUniform)
        return true;
      if (w[2] == kLocation) {
        if (const auto it = places_.find(w[1]); it != places_.end()) {
          Emit(kDecorate, {w[1], kLocation, it->second});
          return true;
        }
      }
      if (target_.places && length >= 4 && (w[2] == kDescriptorSet || w[2] == kBinding)) {
        const auto it = sets_.find(w[1]);
        if (it == sets_.end())
          return Fail(why, "a binding without a descriptor set");
        const SpirvSetPlace &place = target_.places[it->second];
        Emit(kDecorate, {w[1], w[2], w[2] == kDescriptorSet ? place.set : place.binding});
        return true;
      }
      break;
    case kTypeInt:
      if (narrow && w[2] == 64)
        return true;
      if (w[1] == uint_ && uint_done_)
        return true;  // it went before the first array
      uint_done_ |= w[1] == uint_;
      break;
    case kTypeRuntimeArray:
      if (const auto it = array_sizes_.find(w[1]); it != array_sizes_.end()) {
        EmitUint();
        uint32_t &size = size_ids_[it->second];
        if (!size)
          Emit(kConstant, {uint_, size = NewId(), it->second});
        Emit(kTypeArray, {w[1], w[2], size});
        return true;
      }
      break;
    case kConstant:
      if (narrow && wide_types_.contains(w[1])) {
        Pair p;
        p.constant = true;
        p.value = w[3] | uint64_t(length > 4 ? w[4] : 0) << 32;
        pairs_[w[2]] = p;
        return true;
      }
      break;
    case kFunction:
      EmitGlobals();
      break;
    default:
      break;
    }
    if (narrow && globals_done_ && op != kFunction)
      return RewriteWide(at, why);
    if (narrow && !globals_done_ && op >= kTypeVector && op <= kTypePointer) {
      for (uint32_t k = 2; k < length; ++k)
        if (wide_types_.contains(w[k]) && op != kTypePointer && op != kTypeArray)
          return Fail(why, "a type with 64-bit integers");
    }
    Copy(at);
    return true;
  }

  // An instruction of a function, when the module's 64-bit integers go: those the shaders do are an address out of its
  // two halves, a byte offset added to it, and the pointer it makes.
  bool RewriteWide(size_t at, std::string *why) {
    const uint32_t *w = &in_[at];
    const uint32_t length = w[0] >> 16, op = w[0] & 0xFFFF;
    const bool result = length >= 3 && wide_types_.contains(w[1]);
    if (!result) {
      if (op == kBitcast && Wide(w[3])) {
        const Pair p = pairs_[w[3]];
        const uint32_t v = NewId();
        Emit(kCompositeConstruct, {uint2_, v, Half(Lo(p)), Half(Hi(p))});
        Emit(kBitcast, {w[1], w[2], v});  // a pointer out of two 32-bit integers (SPV_KHR_physical_storage_buffer)
        return bad_constant_ ? Fail(why, "a constant address") : true;
      }
      for (uint32_t k = 1; k < length; ++k) {
        // (an operand can be a literal with an id's number: only the operations below take 64-bit integers, so this
        // looks at the ones that could)
        if (Wide(w[k]) && (op == kUConvert || op == kCompositeConstruct || op == kSelect || op == kULessThan ||
                           op == kIAdd || op == kBitwiseAnd || op == kBitwiseOr || op == kShiftLeftLogical || op == 62))
          return Fail(why, "a 64-bit value in another operation");
      }
      Copy(at);
      return true;
    }
    Pair out;
    switch (op) {
    case kUConvert:
      out.lo = w[3];
      break;
    case kBitwiseAnd: {
      const auto a = pairs_.find(w[3]), b = pairs_.find(w[4]);
      if (a == pairs_.end() || b == pairs_.end() || !a->second.constant || !b->second.constant)
        return Fail(why, "a 64-bit and of values");
      out.constant = true;
      out.value = a->second.value & b->second.value;
      break;
    }
    case kShiftLeftLogical: {
      const auto a = pairs_.find(w[3]), b = pairs_.find(w[4]);
      if (a == pairs_.end() || b == pairs_.end() || !b->second.constant || b->second.value != 32 || a->second.constant)
        return Fail(why, "a 64-bit shift other than by 32");
      out.hi = a->second.lo;
      break;
    }
    case kBitwiseOr: {
      const auto a = pairs_.find(w[3]), b = pairs_.find(w[4]);
      if (a == pairs_.end() || b == pairs_.end() || a->second.constant || b->second.constant ||
          (a->second.lo && b->second.lo) || (a->second.hi && b->second.hi))
        return Fail(why, "a 64-bit or of whole values");
      out.lo = a->second.lo ? a->second.lo : b->second.lo;
      out.hi = a->second.hi ? a->second.hi : b->second.hi;
      break;
    }
    case kIAdd: {
      const auto a = pairs_.find(w[3]), b = pairs_.find(w[4]);
      if (a == pairs_.end() || b == pairs_.end() || a->second.constant || b->second.constant ||
          (a->second.hi && b->second.hi))
        return Fail(why, "a 64-bit addition of whole values");
      const uint32_t x = Half(a->second.lo), y = Half(b->second.lo);
      const uint32_t hi = Half(a->second.hi ? a->second.hi : b->second.hi);
      const uint32_t less = NewId(), carry = NewId();
      out.lo = NewId();
      out.hi = NewId();
      Emit(kIAdd, {uint_, out.lo, x, y});
      Emit(kULessThan, {bool_, less, out.lo, y});
      Emit(kSelect, {uint_, carry, less, one_, zero_});
      Emit(kIAdd, {uint_, out.hi, hi, carry});
      break;
    }
    default:
      return Fail(why, "a 64-bit operation it does not know");
    }
    pairs_[w[2]] = out;
    return true;
  }

  const std::vector<uint32_t> &in_;
  const SpirvTarget &target_;
  std::vector<uint32_t> out_;
  uint32_t bound_ = 0;
  std::unordered_map<uint32_t, uint32_t> sets_;  // variable -> the shader's set
  std::unordered_map<uint32_t, uint32_t> array_sizes_;  // an unbounded array of descriptors -> its size now
  std::unordered_map<uint32_t, uint32_t> size_ids_;     // a size -> its constant
  std::unordered_map<uint32_t, uint32_t> places_;       // an input or output -> its location now
  std::unordered_set<uint32_t> unread_;                 // the outputs that go
  uint32_t inputs_ = 0;                                 // the inputs' own locations
  std::unordered_set<uint32_t> wide_types_, wide_values_;
  std::unordered_map<uint32_t, Pair> pairs_;
  uint32_t uint_ = 0, uint2_ = 0, bool_ = 0, zero_ = 0, one_ = 0;
  bool uint_done_ = false, globals_done_ = false, bad_constant_ = false;
};

} // namespace

bool AdaptSpirv(std::vector<uint32_t> &words, const SpirvTarget &target, std::string *why, uint32_t *inputs) {
  std::vector<uint32_t> out;
  Adapter adapter(words, target);
  if (!adapter.Run(out, why))
    return false;
  words.swap(out);
  if (inputs)
    *inputs = adapter.inputs();
  return true;
}

} // namespace renut::gpu
