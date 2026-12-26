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
  kExtInstImport = 11,
  kExtInst = 12,
  kMemoryModel = 14,
  kEntryPoint = 15,
  kExecutionMode = 16,
  kCapability = 17,
  kTypeVoid = 19,
  kTypeBool = 20,
  kTypeInt = 21,
  kTypeFloat = 22,
  kTypeVector = 23,
  kTypeArray = 28,
  kTypeRuntimeArray = 29,
  kTypeStruct = 30,
  kTypePointer = 32,
  kConstant = 43,
  kSpecConstantOp = 52,
  kFunction = 54,
  kFunctionCall = 57,
  kVariable = 59,
  kLoad = 61,
  kStore = 62,
  kAccessChain = 65,
  kInBoundsAccessChain = 66,
  kDecorate = 71,
  kMemberDecorate = 72,
  kCompositeConstruct = 80,
  kCompositeExtract = 81,
  kCompositeInsert = 82,
  kCopyObject = 83,
  kImageQuerySizeLod = 103,
  kImageQuerySize = 104,
  kUConvert = 113,
  kBitcast = 124,
  kIAdd = 128,
  kFAdd = 129,
  kFMul = 133,
  kSelect = 169,
  kIEqual = 170,
  kULessThan = 176,
  kShiftRightLogical = 194,
  kShiftLeftLogical = 196,
  kBitwiseOr = 197,
  kBitwiseAnd = 199,
  kLoopMerge = 246,
  kSelectionMerge = 247,
  kLabel = 248,
  kBranch = 249,
  kBranchConditional = 250,
  kSwitch = 251,
  kKill = 252,
  kReturn = 253,
};
enum Capability : uint32_t {
  kInt64 = 11,
  kShaderNonUniform = 5301,
  kRuntimeDescriptorArray = 5302,
  kSampledImageArrayNonUniformIndexing = 5307,
  kPhysicalStorageBufferAddresses = 5347,
};
enum Decoration : uint32_t {
  kBlock = 2,
  kBufferBlock = 3,
  kArrayStride = 6,
  kBuiltIn = 11,
  kNonWritable = 24,
  kLocation = 30,
  kBinding = 33,
  kDescriptorSet = 34,
  kOffset = 35,
  kNoContraction = 42,
  kNonUniform = 5300,
};
constexpr uint32_t kVertexModel = 0, kFragmentModel = 4, kDepthReplacing = 12;
constexpr uint32_t kPosition = 0, kFragCoord = 15, kFragDepth = 22;  // the built-in variables
constexpr uint32_t kInputStorage = 1, kUniformStorage = 2, kOutputStorage = 3, kPushStorage = 9,
                   kPhysicalStorage = 5349;
// GLSL.std.450: FMin, FMax, FClamp, and the three whose result is the other operand when one is not a number
constexpr uint32_t kFMin = 37, kFMax = 40, kFClamp = 43, kNMin = 79, kNMax = 80, kNClamp = 81;
// (the recompiled shaders' sets of the vertex shader's constants, the pixel shader's, and SharedConstants,
// shader_common.h)
constexpr uint32_t kVertexConstantsShaderSet = 5, kPixelConstantsShaderSet = 6, kSharedConstantsShaderSet = 7;
// A number no constant ever is: something that is not a number, and not one of those anybody makes.
constexpr uint32_t kNoOnesWord = 0x7FB1C2D3;

// A 64-bit value as two 32-bit ones (ids; 0: the half is known to be 0), or a constant; or, when the vertex data comes
// from a buffer, its address ('base') and the byte offset added to it so far (an id; 0: none).
struct Pair {
  uint32_t lo = 0, hi = 0;
  bool constant = false;
  uint64_t value = 0;
  bool base = false;
  uint32_t offset = 0;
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

  // Whether the module's 64-bit integers go.
  bool Narrow() const { return !wide_types_.empty() && (!target_.int64 || fetches_); }

  // Where the values that index textures and make addresses come from: an instruction of a function, as Survey meets it.
  // False for an array of descriptors indexed by something else.
  bool Trace(const uint32_t *w, uint32_t length, uint32_t op, size_t at) {
    const auto word_of = [&](uint32_t id) {
      const auto it = words_.find(id);
      return it == words_.end() ? ~0u : it->second;
    };
    switch (op) {
    case kAccessChain:
    case kInBoundsAccessChain: {
      if (const auto block = blocks_.find(w[3]); block != blocks_.end()) {
        uint32_t index[3] = {};
        if (length < 5 || length > 7)
          return true;
        for (uint32_t k = 4; k < length; ++k) {
          const auto it = constants_.find(w[k]);
          if (it == constants_.end())
            return true;  // (bools and the like by a number of their own)
          index[k - 4] = it->second;
        }
        if (block->second == kPushStorage) {
          if (length == 5)
            pointer_words_[w[2]] = member_offsets_[uint64_t(block_types_[w[3]]) << 32 | index[0]] / 4;
        } else if (length == 7) {
          pointer_words_[w[2]] = index[1] * 4 + index[2];  // rows of four words
        } else if (length == 6) {
          pointer_rows_[w[2]] = index[1] * 4;
        }
        return true;
      }
      if (!target_.bounded || !sets_.contains(w[3]) || !bounded_variables_.contains(w[3]) || length != 5 ||
          constants_.contains(w[4]))
        return true;
      const uint32_t word = word_of(w[4]);
      const uint32_t place = word == ~0u || !target_.place_of ? ~0u : target_.place_of(word);
      if (place == ~0u)
        return false;
      fixed_[at] = place;
      place_ids_.try_emplace(place, 0);
      return true;
    }
    case kLoad:
      if (const auto it = pointer_words_.find(w[3]); it != pointer_words_.end())
        words_[w[2]] = it->second;
      else if (const auto row = pointer_rows_.find(w[3]); row != pointer_rows_.end())
        rows_[w[2]] = row->second;
      return true;
    case kCompositeExtract:
      if (const auto row = rows_.find(w[3]); row != rows_.end() && length == 5)
        words_[w[2]] = row->second + w[4];
      return true;
    case kBitwiseAnd: {  // the slot's bits alone
      const uint32_t a = word_of(w[3]), b = word_of(w[4]);
      if (a != ~0u && constants_.contains(w[4]))
        words_[w[2]] = a;
      else if (b != ~0u && constants_.contains(w[3]))
        words_[w[2]] = b;
      return true;
    }
    case kCopyObject:
    case kBitcast:
      if (const uint32_t word = word_of(w[3]); word != ~0u)
        words_[w[2]] = word;
      return true;
    default:
      return true;
    }
  }

  // The blocks that do nothing but discard the pixel (SpirvTarget::opaque), when each is only one of the two sides of a
  // branch: without them the branch goes on to the other one.
  bool SurveyKills(std::string *why) {
    size_t kills = 0;
    for (size_t i = kHeaderWords; i < in_.size(); i += in_[i] >> 16) {
      const uint32_t op = in_[i] & 0xFFFF;
      kills += op == kKill;
      if (const size_t next = i + (in_[i] >> 16); op == kLabel && next < in_.size() && (in_[next] & 0xFFFF) == kKill)
        kills_.insert(in_[i + 1]);
    }
    if (kills != kills_.size())
      return Fail(why, "a discard among other instructions");
    uint32_t before = 0;
    for (size_t i = kHeaderWords; i < in_.size(); i += in_[i] >> 16) {
      const uint32_t *w = &in_[i];
      const uint32_t length = w[0] >> 16, op = w[0] & 0xFFFF;
      bool bad = false;
      switch (op) {
      case kSelectionMerge:
      case kBranch:
        bad = kills_.contains(w[1]);
        break;
      case kLoopMerge:
        bad = kills_.contains(w[1]) || kills_.contains(w[2]);
        break;
      case kSwitch:
        for (uint32_t k = 2; k < length; ++k)  // (a case's number can be a label's: then it is not adapted, no more)
          bad |= kills_.contains(w[k]);
        break;
      case kBranchConditional: {
        const bool first = kills_.contains(w[2]), second = kills_.contains(w[3]);
        bad = (first && second) || ((first || second) && before == kLoopMerge);
        break;
      }
      default:
        break;
      }
      if (bad)
        return Fail(why, "a discard other than one side of a branch");
      before = op;
    }
    return true;
  }

  // What the options for the drivers' faults need: of a vertex shader its position, of a pixel shader its colour and
  // its depth.
  bool SurveyFaults(bool vertex, const std::unordered_map<uint32_t, uint32_t> &builtins,
                    const std::unordered_map<uint32_t, uint32_t> &locations, const std::vector<uint32_t> &input_variables,
                    const std::vector<uint32_t> &output_variables, std::string *why) {
    for (uint32_t variable : output_variables) {
      const auto built = builtins.find(variable);
      if (vertex ? built != builtins.end() && built->second == kPosition
                 : built == builtins.end() && locations.contains(variable) && !stored_)
        stored_ = variable;
      if (!vertex && built != builtins.end() && built->second == kFragDepth)
        late_ = false;  // (it gives a depth already)
    }
    size_t stores = 0, returns = 0;
    bool calls = false;
    for (size_t i = kHeaderWords; i < in_.size(); i += in_[i] >> 16) {
      const uint32_t op = in_[i] & 0xFFFF;
      stores += op == kStore && stored_ && in_[i + 1] == stored_;
      returns += op == kReturn;
      calls |= op == kFunctionCall;
    }
    const bool ranges = vertex && target_.depth_range_word;
    if (ranges || target_.reads_all) {
      if (!stores || !float_ || !float4_)
        return Fail(why, vertex ? "no position" : "no colour");
      if (ranges && !shared_variable_)
        return Fail(why, "no shared constants");
      for (uint32_t index : {0u, target_.depth_range_word / 4, target_.depth_range_word % 4,
                             (target_.depth_range_word + 1) / 4, (target_.depth_range_word + 1) % 4})
        place_ids_.try_emplace(index, 0);
    }
    if (ranges) {
      for (size_t i = 0; i < stores * 3; ++i)
        exact_.push_back(NewId());
    }
    if (target_.reads_all) {
      place_ids_.try_emplace(kNoOnesWord, 0);
      for (uint32_t set : {vertex ? kVertexConstantsShaderSet : kPixelConstantsShaderSet, kSharedConstantsShaderSet}) {
        uint32_t own = 0;
        for (const auto &[variable, its_set] : sets_)
          own = its_set == set ? variable : own;
        // (what a shader still reads of SharedConstants once its textures' places are constants and its alpha test is
        // gone may be nothing)
        if (own && (vertex || set != kSharedConstantsShaderSet))
          continue;
        if (set == kSharedConstantsShaderSet && own && own != shared_variable_)
          return Fail(why, "shared constants of another kind");
        if (!own && (!target_.places || set >= target_.place_count))
          return Fail(why, "a buffer with no place");
        reads_.push_back({own ? own : NewId(), set, own != 0});
        if (!own && !read_block_) {
          read_block_ = NewId();
          read_pointer_ = NewId();
        }
      }
    }
    if (late_) {
      if (returns != 1 || calls || !float_ || !float4_)
        return Fail(why, "more than one end");
      for (uint32_t variable : input_variables)
        if (const auto built = builtins.find(variable); built != builtins.end() && built->second == kFragCoord)
          pixel_ = variable;
      if (!pixel_)
        interface_.push_back(own_pixel_ = pixel_ = NewId());
      interface_.push_back(depth_ = NewId());
    }
    return true;
  }

  // What the module declares: the ids the rewrite needs, and whether it needs one.
  bool Survey(std::string *why) {
    bool functions = false, vertex = false, fragment = false;
    std::unordered_map<uint32_t, uint32_t> builtins;  // variable -> which built-in one it is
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
      case kCapability:
        fetches_ |= w[1] == kPhysicalStorageBufferAddresses && target_.fetch.count != 0;
        break;
      case kExtInstImport:
        glsl_ = w[1];
        break;
      case kMemberDecorate:
        if (length >= 5 && w[3] == kOffset)
          member_offsets_[uint64_t(w[1]) << 32 | w[2]] = w[4];
        break;
      case kConstant:
        if (length == 4)
          constants_[w[2]] = w[3];
        break;
      case kEntryPoint:
        vertex = w[1] == kVertexModel;
        fragment = w[1] == kFragmentModel;
        break;
      case kDecorate:
        if (length >= 4 && w[2] == kLocation)
          locations[w[1]] = w[3];
        if (length >= 4 && w[2] == kBuiltIn)
          builtins[w[1]] = w[3];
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
      case kTypeFloat:
        if (w[2] == 32)
          float_ = w[1];
        break;
      case kImageQuerySizeLod:
      case kImageQuerySize:
        asks_size_ = true;
        break;
      case kIEqual:  // (a scale's code: Rewrite's kSelect)
        for (uint32_t k : {3u, 4u})
          if (const auto it = constants_.find(w[k]); it != constants_.end() && (it->second == 4 || it->second == 6))
            codes_[w[2]] = it->second;
        break;
      case kTypeVector:
        if (w[3] == 4 && uint_ && w[2] == uint_)
          uint4_.insert(w[1]);
        if (w[3] == 4 && float_ && w[2] == float_)
          float4_ = w[1];
        if (w[3] == 2 && uint_ && w[2] == uint_)
          uint2_ = w[1];
        else if (wide_types_.contains(w[2]) && Narrow())
          return Fail(why, "a vector of 64-bit integers");
        break;
      case kTypeRuntimeArray:
        runtime_arrays.insert(w[1]);
        break;
      case kTypePointer:
        pointees[w[1]] = w[3];
        pointer_types_.try_emplace(uint64_t(w[2]) << 32 | w[3], w[1]);
        if (w[2] == kUniformStorage && uint_ && w[3] == uint_)
          uniform_uint_ = w[1];
        else if (w[2] == kPhysicalStorage)
          physical_types_.insert(w[1]);
        break;
      case kVariable:
        variables[w[2]] = w[1];
        if (w[3] == kPushStorage || (w[3] == kUniformStorage && sets_.contains(w[2]) &&
                                     sets_[w[2]] == kSharedConstantsShaderSet)) {
          blocks_[w[2]] = w[3];
          block_types_[w[2]] = pointees[w[1]];
          if (w[3] == kUniformStorage)
            shared_variable_ = w[2];
        }
        if (sets_.contains(w[2]) && runtime_arrays.contains(pointees[w[1]]))
          bounded_variables_.insert(w[2]);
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
      if (functions && Narrow() && length >= 3 && wide_types_.contains(w[1]) && op != kFunction)
        wide_values_.insert(w[2]);
      if (functions && (target_.bounded || fetches_) && !Trace(w, length, op, i))
        return Fail(why, "an array of descriptors indexed by something the constants do not hold");
      i += length;
    }
    if (!uint_)
      uint_ = NewId();  // declared where the first rewrite needs it
    if (fetches_) {
      fetch_array_ = NewId();
      fetch_block_ = NewId();
      fetch_pointer_ = NewId();
      fetch_variable_ = NewId();
    }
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
    late_ = fragment && target_.late_tests;
    if (fragment && target_.opaque && !SurveyKills(why))
      return false;
    if ((vertex && (target_.depth_range_word || target_.reads_all)) || (fragment && (target_.late_tests || target_.reads_all)))
      return SurveyFaults(vertex, builtins, locations, input_variables, output_variables, why);
    return true;
  }

  void EmitUint() {
    if (!uint_done_)
      Emit(kTypeInt, {uint_, 32, 0});
    uint_done_ = true;
  }

  // The buffer of the vertex data's decorations, after the module's own. (SPIR-V 1.0's storage buffer: a block of the
  // Uniform storage class with the decoration BufferBlock; read alone, which is all a vertex shader may do on a Mali.)
  void EmitDecorations() {
    if (decorations_done_)
      return;
    decorations_done_ = true;
    for (uint32_t id : exact_)  // (as every sum the position comes from: two shaders of one place, the same depth)
      Emit(kDecorate, {id, kNoContraction});
    if (read_block_) {
      Emit(kMemberDecorate, {read_block_, 0, kOffset, 0});
      Emit(kDecorate, {read_block_, kBlock});
    }
    for (const Read &read : reads_) {
      if (read.own)
        continue;
      Emit(kDecorate, {read.variable, kDescriptorSet, target_.places[read.set].set});
      Emit(kDecorate, {read.variable, kBinding, target_.places[read.set].binding});
    }
    if (own_pixel_)
      Emit(kDecorate, {own_pixel_, kBuiltIn, kFragCoord});
    if (depth_)
      Emit(kDecorate, {depth_, kBuiltIn, kFragDepth});
    if (!fetches_)
      return;
    Emit(kDecorate, {fetch_array_, kArrayStride, 4});
    Emit(kMemberDecorate, {fetch_block_, 0, kNonWritable});
    Emit(kMemberDecorate, {fetch_block_, 0, kOffset, 0});
    Emit(kDecorate, {fetch_block_, kBufferBlock});
    Emit(kDecorate, {fetch_variable_, kDescriptorSet, target_.fetch.set});
    Emit(kDecorate, {fetch_variable_, kBinding, target_.fetch.binding});
  }

  // The type of the pointers to 'type' in a storage class: the module's own, or one more.
  uint32_t Pointer(uint32_t storage, uint32_t type) {
    uint32_t &id = pointer_types_[uint64_t(storage) << 32 | type];
    if (!id)
      Emit(kTypePointer, {id = NewId(), storage, type});
    return id;
  }

  // What the options for the drivers' faults need of them (SurveyFaults).
  void EmitFaultGlobals() {
    if (!exact_.empty() || !reads_.empty()) {
      EmitUint();
      uniform_uint_ = Pointer(kUniformStorage, uint_);
    }
    if (!reads_.empty()) {
      if (!bool_)
        Emit(kTypeBool, {bool_ = NewId()});
      Emit(kConstant, {float_, one_float_ = NewId(), 0x3F800000});  // 1.0
      if (read_block_) {
        if (uint4_.empty()) {
          const uint32_t type = NewId();
          Emit(kTypeVector, {type, uint_, 4});
          uint4_.insert(type);
        }
        Emit(kTypeStruct, {read_block_, *uint4_.begin()});
        Emit(kTypePointer, {read_pointer_, kUniformStorage, read_block_});
      }
      for (const Read &read : reads_) {
        if (!read.own)
          Emit(kVariable, {read_pointer_, read.variable, kUniformStorage});
      }
    }
    if (depth_) {
      if (own_pixel_)
        Emit(kVariable, {Pointer(kInputStorage, float4_), own_pixel_, kInputStorage});
      Emit(kVariable, {Pointer(kOutputStorage, float_), depth_, kOutputStorage});
    }
  }

  // The types and constants the function bodies need, before the first function.
  void EmitGlobals() {
    if (globals_done_)
      return;
    globals_done_ = true;
    EmitFaultGlobals();
    if (target_.small_scales && asks_size_ && float_) {
      Emit(kConstant, {float_, half_ = NewId(), 0x3F000000});            // 0.5
      Emit(kConstant, {float_, three_quarters_ = NewId(), 0x3F400000});  // 0.75
    }
    for (auto &[place, id] : place_ids_) {
      EmitUint();
      Emit(kConstant, {uint_, id = NewId(), place});
    }
    if (fetches_) {
      EmitUint();
      Emit(kConstant, {uint_, zero_ = NewId(), 0});
      Emit(kConstant, {uint_, one_ = NewId(), 1});
      Emit(kConstant, {uint_, two_ = NewId(), 2});
      if (!uniform_uint_)
        Emit(kTypePointer, {uniform_uint_ = NewId(), kUniformStorage, uint_});
      Emit(kTypeRuntimeArray, {fetch_array_, uint_});
      Emit(kTypeStruct, {fetch_block_, fetch_array_});
      Emit(kTypePointer, {fetch_pointer_, kUniformStorage, fetch_block_});
      Emit(kVariable, {fetch_pointer_, fetch_variable_, kUniformStorage});
      return;
    }
    if (!Narrow())
      return;
    EmitUint();
    if (!bool_)
      Emit(kTypeBool, {bool_ = NewId()});
    if (!uint2_)
      Emit(kTypeVector, {uint2_ = NewId(), uint_, 2});
    Emit(kConstant, {uint_, zero_ = NewId(), 0});
    Emit(kConstant, {uint_, one_ = NewId(), 1});
  }

  // One of the numbers of place_ids_, by its constant.
  uint32_t Index(uint32_t value) { return place_ids_[value]; }

  // A word of SharedConstants (rows of four).
  uint32_t SharedFloat(uint32_t word) {
    const uint32_t pointer = NewId(), bits = NewId(), value = NewId();
    Emit(kAccessChain, {uniform_uint_, pointer, shared_variable_, Index(0), Index(word / 4), Index(word % 4)});
    Emit(kLoad, {uint_, bits, pointer});
    Emit(kBitcast, {float_, value, bits});
    return value;
  }

  // What a vertex shader gives as its position, or a pixel shader as its colour, with what the options add to it.
  void StoreResult(uint32_t value) {
    if (!exact_.empty()) {
      const uint32_t a = SharedFloat(target_.depth_range_word), b = SharedFloat(target_.depth_range_word + 1);
      const uint32_t z = NewId(), w = NewId(), out = NewId();
      const uint32_t *exact = &exact_[exact_used_];
      exact_used_ += 3;
      Emit(kCompositeExtract, {float_, z, value, 2});
      Emit(kCompositeExtract, {float_, w, value, 3});
      Emit(kFMul, {float_, exact[0], z, a});
      Emit(kFMul, {float_, exact[1], w, b});
      Emit(kFAdd, {float_, exact[2], exact[0], exact[1]});
      Emit(kCompositeInsert, {float4_, out, exact[2], value, 2});
      value = out;
    }
    // One more, if a word of the buffer were the number no one writes: only then, but the driver has to look.
    for (const Read &read : reads_) {
      const uint32_t pointer = NewId(), word = NewId(), odd = NewId(), x = NewId(), more = NewId(), first = NewId(),
                     out = NewId();
      if (read.own)
        Emit(kAccessChain, {uniform_uint_, pointer, read.variable, Index(0), Index(0), Index(0)});
      else
        Emit(kAccessChain, {uniform_uint_, pointer, read.variable, Index(0), Index(0)});
      Emit(kLoad, {uint_, word, pointer});
      Emit(kIEqual, {bool_, odd, word, Index(kNoOnesWord)});
      Emit(kCompositeExtract, {float_, x, value, 0});
      Emit(kFAdd, {float_, more, x, one_float_});
      Emit(kSelect, {float_, first, odd, more, x});
      Emit(kCompositeInsert, {float4_, out, first, value, 0});
      value = out;
    }
    Emit(kStore, {stored_, value});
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
    const bool narrow = Narrow();
    if (op >= kTypeVoid && op <= kSpecConstantOp)
      EmitDecorations();
    if (!unread_.empty() && op != kDecorate && op != kEntryPoint && Unread(w, length)) {
      if (op == kName || op == kVariable || op == kStore)
        return true;
      return Fail(why, "an output nothing reads used for something else");
    }
    switch (op) {
    case kEntryPoint:
      if (!unread_.empty() || !interface_.empty()) {
        // the model, the function, its name (up to the word with the final 0), then the variables
        uint32_t k = 3;
        while (k < length && (w[k] >> 24) != 0)
          ++k;
        const size_t start = out_.size();
        out_.insert(out_.end(), w, w + std::min(k + 1, length));
        for (++k; k < length; ++k)
          if (!unread_.contains(w[k]))
            out_.push_back(w[k]);
        out_.insert(out_.end(), interface_.begin(), interface_.end());
        out_[start] = uint32_t(out_.size() - start) << 16 | op;
        return true;
      }
      break;
    case kExecutionMode:
      Copy(at);
      if (depth_ && !mode_done_)
        Emit(kExecutionMode, {w[1], kDepthReplacing});
      mode_done_ = true;
      return true;
    case kLabel:
      if (kills_.contains(w[1]))
        return true;
      break;
    case kKill:
      if (!kills_.empty())  // (every one: SurveyKills)
        return true;
      break;
    case kSelectionMerge:
      if (const uint32_t *next = w + length; !kills_.empty() && (next[0] & 0xFFFF) == kBranchConditional &&
                                             (kills_.contains(next[2]) || kills_.contains(next[3])))
        return true;
      break;
    case kBranchConditional:
      if (kills_.contains(w[2]) || kills_.contains(w[3])) {
        Emit(kBranch, {kills_.contains(w[2]) ? w[3] : w[2]});
        return true;
      }
      break;
    case kStore:
      if (stored_ && w[1] == stored_ && (!exact_.empty() || !reads_.empty())) {
        StoreResult(w[2]);
        return true;
      }
      break;
    case kReturn:
      if (depth_) {
        const uint32_t place = NewId(), z = NewId();
        Emit(kLoad, {float4_, place, pixel_});
        Emit(kCompositeExtract, {float_, z, place, 2});
        Emit(kStore, {depth_, z});
      }
      break;
    case kCapability:
      if (w[1] == kInt64 && (!target_.int64 || fetches_))
        return true;
      // (indexed by constants alone, an array of textures needs no capability)
      if (target_.bounded && (w[1] == kShaderNonUniform || w[1] == kSampledImageArrayNonUniformIndexing ||
                              w[1] == kRuntimeDescriptorArray))
        return true;
      if (fetches_ && w[1] == kPhysicalStorageBufferAddresses)
        return true;
      break;
    case kExtension: {
      const char *name = reinterpret_cast<const char *>(w + 1);
      if (target_.bounded && std::strncmp(name, "SPV_EXT_descriptor_indexing", (length - 1) * 4) == 0)
        return true;
      if (fetches_ && (std::strncmp(name, "SPV_KHR_physical_storage_buffer", (length - 1) * 4) == 0 ||
                       std::strncmp(name, "SPV_EXT_physical_storage_buffer", (length - 1) * 4) == 0))
        return true;
      break;
    }
    case kMemoryModel:
      if (fetches_) {
        Emit(kMemoryModel, {0, w[2]});  // Logical
        return true;
      }
      break;
    case kExtInst:
      if (target_.number_safe && w[3] == glsl_ && (w[4] == kFMin || w[4] == kFMax || w[4] == kFClamp)) {
        Copy(at);
        out_[out_.size() - length + 4] = w[4] == kFMin ? kNMin : w[4] == kFMax ? kNMax : kNClamp;
        return true;
      }
      break;
    case kAccessChain:
    case kInBoundsAccessChain:
      if (const auto it = fixed_.find(at); it != fixed_.end()) {
        Emit(op, {w[1], w[2], w[3], place_ids_[it->second]});
        return true;
      }
      break;
    case kTypePointer:
      if (fetches_ && physical_types_.contains(w[1]))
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
    case kSelect:
      // renutTextureScale: code == 4 ? 3.0 : ..., code == 6 ? 6.0 : ...
      if (half_ && w[1] == float_ && codes_.contains(w[3])) {
        const auto value = constants_.find(w[4]);
        const uint32_t code = codes_[w[3]];
        if (value != constants_.end() && value->second == (code == 4 ? 0x40400000u : 0x40C00000u)) {
          Emit(kSelect, {w[1], w[2], w[3], code == 4 ? half_ : three_quarters_, w[5]});
          return true;
        }
      }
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
    if (!result && fetches_) {
      if (op == kBitcast && Wide(w[3])) {
        const Pair &p = pairs_[w[3]];
        if (!p.base || !physical_types_.contains(w[1]))
          return Fail(why, "an address other than the vertex data's");
        fetch_pointers_[w[2]] = p.offset;
        return true;
      }
      if (op == kLoad) {
        if (const auto it = fetch_pointers_.find(w[3]); it != fetch_pointers_.end())
          return Fetch(w[1], w[2], it->second, why);
      }
      if (op == kStore && fetch_pointers_.contains(w[1]))
        return Fail(why, "memory written by address");
    }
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
      if (fetches_) {
        const auto lo = words_.find(out.lo), hi = words_.find(out.hi);
        if (lo == words_.end() || hi == words_.end() || lo->second != target_.fetch_word ||
            hi->second != target_.fetch_word + 1)
          return Fail(why, "an address other than the vertex data's");
        out = Pair{};
        out.base = true;
      }
      break;
    }
    case kIAdd: {
      const auto a = pairs_.find(w[3]), b = pairs_.find(w[4]);
      if (a == pairs_.end() || b == pairs_.end() || a->second.constant || b->second.constant ||
          (a->second.hi && b->second.hi))
        return Fail(why, "a 64-bit addition of whole values");
      if (fetches_) {
        const Pair &base = a->second.base ? a->second : b->second, &more = a->second.base ? b->second : a->second;
        if (!base.base || more.base || more.hi || !more.lo)
          return Fail(why, "a 64-bit addition other than to the vertex data's address");
        out.base = true;
        out.offset = more.lo;
        if (base.offset)
          Emit(kIAdd, {uint_, out.offset = NewId(), base.offset, more.lo});
        break;
      }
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

  // A load by address, from the buffer: a 32-bit integer, or four of them in a row.
  bool Fetch(uint32_t type, uint32_t result, uint32_t offset, std::string *why) {
    const auto word = [&](uint32_t id, uint32_t index) {
      const uint32_t pointer = NewId();
      Emit(kAccessChain, {uniform_uint_, pointer, fetch_variable_, zero_, index});
      Emit(kLoad, {uint_, id, pointer});
    };
    uint32_t index = zero_;
    if (offset)
      Emit(kShiftRightLogical, {uint_, index = NewId(), offset, two_});
    if (type == uint_) {
      word(result, index);
      return true;
    }
    if (const auto it = uint4_.find(type); it == uint4_.end())
      return Fail(why, "a load by address of something else");
    uint32_t parts[4];
    for (uint32_t i = 0; i < 4; ++i) {
      if (i)
        Emit(kIAdd, {uint_, index = NewId(), index, one_});
      word(parts[i] = NewId(), index);
    }
    Emit(kCompositeConstruct, {type, result, parts[0], parts[1], parts[2], parts[3]});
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
  uint32_t uint_ = 0, uint2_ = 0, bool_ = 0, zero_ = 0, one_ = 0, two_ = 0, glsl_ = 0;
  bool uint_done_ = false, globals_done_ = false, bad_constant_ = false, decorations_done_ = false;
  // The render scales (SpirvTarget::small_scales): whether the shader asks how large a texture is, and what compares a
  // scale's code with 4 or 6.
  uint32_t float_ = 0, half_ = 0, three_quarters_ = 0;
  bool asks_size_ = false;
  std::unordered_map<uint32_t, uint32_t> codes_;
  // The indices of the arrays of descriptors, and the addresses, back to the constants they are read from (Trace).
  std::unordered_map<uint32_t, uint32_t> constants_;       // 32-bit constant -> its value
  std::unordered_map<uint64_t, uint32_t> member_offsets_;  // struct << 32 | member -> its byte
  std::unordered_map<uint32_t, uint32_t> blocks_, block_types_;  // SharedConstants, push constants -> storage, struct
  std::unordered_set<uint32_t> bounded_variables_;         // the arrays of descriptors
  std::unordered_map<uint32_t, uint32_t> pointer_words_, pointer_rows_, words_, rows_;  // id -> the constants' word
  std::unordered_map<size_t, uint32_t> fixed_;             // an access chain's place in the module -> its index now
  std::unordered_map<uint32_t, uint32_t> place_ids_;       // an index -> its constant
  // The vertex data's buffer.
  bool fetches_ = false;
  uint32_t fetch_array_ = 0, fetch_block_ = 0, fetch_pointer_ = 0, fetch_variable_ = 0, uniform_uint_ = 0;
  std::unordered_set<uint32_t> physical_types_, uint4_;
  std::unordered_map<uint32_t, uint32_t> fetch_pointers_;  // a pointer by address -> the byte offset it is at
  // For the drivers' faults (SurveyFaults).
  std::unordered_map<uint64_t, uint32_t> pointer_types_;   // storage class << 32 | type -> the pointers to it
  std::unordered_set<uint32_t> kills_;                     // the blocks that discard the pixel, which go
  uint32_t float4_ = 0, one_float_ = 0, shared_variable_ = 0;
  uint32_t stored_ = 0;                                    // the position, or the colour
  std::vector<uint32_t> exact_;                            // the depth range's sums, three for each store of it
  size_t exact_used_ = 0;
  struct Read {
    uint32_t variable, set;
    bool own;  // the module's
  };
  std::vector<Read> reads_;
  uint32_t read_block_ = 0, read_pointer_ = 0;             // the type of those it lacks: four words of one
  bool late_ = false, mode_done_ = false;
  uint32_t pixel_ = 0, own_pixel_ = 0, depth_ = 0;         // the pixel's place (own_pixel_: it had none), its depth
  std::vector<uint32_t> interface_;                        // the variables the entry point does not name yet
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
