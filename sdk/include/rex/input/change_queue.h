/**
 * @file        rex/input/change_queue.h
 * @brief       A controller's presses and releases in the order they came, for a game that reads it once a frame.
 *
 * mk9-lauta (2026-12-23). Read as "how is it now" at each frame, what was pressed and let go between two reads never
 * happened. At 60 frames a second nobody is that fast, but a frame can take longer: an online fight waiting for the
 * other player's inputs stood up to 150 ms (56 waits in 10 s, in a player's log), and a special move done meanwhile
 * lost its directions: its last button, still held, came out alone (the players' "the game eats my inputs").
 *
 * Here every change waits its turn. A frame takes the changes that came since the frame before, in order, but never two
 * of the same control (a press let go within a frame is a press in this one and a release in the next). After a long
 * wait the changes come out over the next frames as far apart as they were done, a little faster until none is left.
 * With the game at its pace nothing changes: a frame takes all there is.
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rex::input {

class ChangeQueue {
 public:
  struct Change {
    uint64_t at_us = 0;
    int32_t value = 0;     // whatever the driver keeps with it (an axis' position)
    uint16_t control = 0;  // the driver's own number for a key, a button or a stick's direction
    bool down = false;
  };

  // A control went down or up at at_us (any clock, the same one TakeFrame gets).
  void Push(uint64_t at_us, uint16_t control, bool down, int32_t value = 0) {
    if (down) {
      // A worn switch bounces: let go and pressed again within a few milliseconds is one press held all along. Nobody
      // presses twice that fast, and read once a frame it hardly ever showed.
      for (size_t i = changes_.size(); i-- > 0;) {
        if (changes_[i].control != control) continue;
        if (!changes_[i].down && at_us - changes_[i].at_us < kBounceUs) {
          changes_.erase(changes_.begin() + ptrdiff_t(i));
          return;
        }
        break;
      }
    }
    if (changes_.size() >= kMost) changes_.erase(changes_.begin());
    changes_.push_back({at_us, value, control, down});
  }

  // A frame starts at now_us: apply(change) for each of the changes it takes, in order.
  template <typename Apply>
  void TakeFrame(uint64_t now_us, Apply&& apply) {
    const uint64_t frame = Pace(now_us);
    size_t taken = 0;
    // from before a wait too long to make up for: only where each control ended counts
    while (taken < changes_.size() && Age(now_us, changes_[taken]) > kOldestUs) apply(changes_[taken++]);
    if (taken < changes_.size()) {
      const uint64_t first = changes_[taken].at_us;
      const uint64_t behind = Age(now_us, changes_[taken]);
      // the game at its pace (a frame, or a late one): all of them. After a wait: a frame and a half's worth from the
      // first one, more with more behind
      const uint64_t until =
          behind <= frame * 2 ? UINT64_MAX : first + std::max<uint64_t>(frame + frame / 2, behind / 4);
      const size_t start = taken;
      while (taken < changes_.size() && changes_[taken].at_us <= until) {
        const uint16_t control = changes_[taken].control;
        const bool again = std::any_of(changes_.begin() + ptrdiff_t(start), changes_.begin() + ptrdiff_t(taken),
                                       [control](const Change& c) { return c.control == control; });
        if (again) break;
        apply(changes_[taken++]);
      }
    }
    changes_.erase(changes_.begin(), changes_.begin() + ptrdiff_t(taken));
  }

  // Every change at once, nothing left for later: nobody plays (a menu in front of the game).
  template <typename Apply>
  void TakeAll(Apply&& apply) {
    for (const Change& change : changes_) apply(change);
    changes_.clear();
  }

  // A change of this control waits for a later frame.
  bool Waiting(uint16_t control) const {
    return std::any_of(changes_.begin(), changes_.end(), [control](const Change& c) { return c.control == control; });
  }
  bool empty() const { return changes_.empty(); }
  size_t size() const { return changes_.size(); }
  void Clear() { changes_.clear(); }

 private:
  static constexpr uint64_t kBounceUs = 10'000;
  static constexpr uint64_t kOldestUs = 250'000;
  static constexpr uint64_t kFastestFrameUs = 8'000, kSlowestFrameUs = 100'000;
  static constexpr size_t kMost = 512, kPaces = 9;

  static uint64_t Age(uint64_t now_us, const Change& change) {
    return now_us > change.at_us ? now_us - change.at_us : 0;
  }

  // How long the game's frames take: the middle one of the last few (a wait now and then does not move it).
  uint64_t Pace(uint64_t now_us) {
    if (last_us_ && now_us > last_us_) {
      paces_[next_pace_] = std::clamp<uint64_t>(now_us - last_us_, kFastestFrameUs, kSlowestFrameUs);
      next_pace_ = (next_pace_ + 1) % kPaces;
    }
    last_us_ = now_us;
    uint64_t sorted[kPaces];
    std::copy(std::begin(paces_), std::end(paces_), sorted);
    std::nth_element(std::begin(sorted), std::begin(sorted) + kPaces / 2, std::end(sorted));
    return sorted[kPaces / 2];
  }

  std::vector<Change> changes_;
  uint64_t paces_[kPaces] = {16'667, 16'667, 16'667, 16'667, 16'667, 16'667, 16'667, 16'667, 16'667};
  size_t next_pace_ = 0;
  uint64_t last_us_ = 0;
};

}  // namespace rex::input
