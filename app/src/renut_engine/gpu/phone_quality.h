/**
 * mk9-lauta (2026-12-25): what a phone draws, kept to what it can: the game runs at 60 frames a second whatever the
 * phone (its fights are counted in frames), so the picture gives way: first the resolution, then, when the lowest is
 * still too much, every other frame.
 *
 * A PC's dynamic resolution (sa2_renut_pacing.cpp) goes by the GPU's own time of a frame. A phone's says less: its clock
 * goes down until the work takes most of the frame, so a GPU with nothing to spare and one at a third of its speed
 * measure the same; and a tiled GPU's frames overlap, each one's time counting part of the one before. So here only
 * frames that come late lower anything (by the GPU's time or by how far apart the drawn frames came, whichever is less),
 * and what was lowered is tried again: at once when the numbers leave no doubt, else after a while that doubles with each
 * try that fails. A menu says nothing of what a fight takes: only a fight raises.
 *
 * Online (2026-12-26, issue #42: a phone that did 60 alone was left at 30 for whole matches): what the game waits for the
 * other players is not this phone's work (others), nor is a fight's opening like the rest of it (Pause); and a picture
 * halved for the processor comes back when a drawn frame leaves the processor room, which can be measured, where what
 * the GPU would do with all of them cannot.
 *
 * Only numbers come in and go out: tools/android/quality_sim plays phones of every kind against it.
 */
#pragma once

#include <algorithm>
#include <cstdint>

namespace sa2::renut {

class PhoneQuality {
public:
  static constexpr double kFrame = 1000.0 / 60.0;
  static constexpr double kFixed = 0.25;  // of the GPU's time, what the resolution does not change (the vertices)

  struct Limits {
    int chosen = 0;             // the player's resolution, a level (0 the lowest)
    const double *pixels = nullptr;  // each level's
    bool resolution = true;     // mk9_dynamic_resolution
    bool skip = true;           // mk9_draw_mode auto
    bool half = false;          // mk9_draw_mode half: every other frame whatever happens
    bool fight = true;          // in a fight
    bool steady = false;        // against somebody online: nothing that may not hold is tried
  };

  int level() const { return level_; }
  bool skipping() const { return skipping_; }
  bool processor() const { return processor_; }  // every other frame is for the processor's sake, not the GPU's
  const char *why() const { return why_; }
  double own() const { return last_own_; }  // ms of the processor's a drawn frame took, in the last window

  void Start(int level, bool skipping, bool processor = false) {
    *this = PhoneQuality{};
    level_ = level;
    skipping_ = skipping;
    processor_ = processor;
    started_ = true;
  }

  // The Swaps from the last one to this one say nothing (a fight online being set up), nor do those right after it.
  void Pause(double now) {
    swaps_ = late_ = drawn_ = long_ = slow_ = 0;
    sum_ = long_sum_ = own_ = 0.0;
    last_ = -1.0;
    quiet_until_ = std::max(quiet_until_, now + 0.5);
  }

  // One Swap, at 'now' (seconds). wait: from the last one's release to this one (ms), others: how much of it the game
  // waited for other players; drawn: that frame was. gpu: a function that gives the median time (ms) of the frames the
  // GPU drew since it was last called, 0 when it does not know. True: level() or skipping() changed.
  template <typename Gpu>
  bool Frame(double now, double wait, double others, bool drawn, const Limits &limits, Gpu &&gpu) {
    if (!started_)
      Start(limits.chosen, false);
    // what the player no longer allows
    bool changed = false;
    if (level_ > limits.chosen || (!limits.resolution && level_ != limits.chosen)) {
      level_ = limits.chosen;
      changed = true;
    }
    if (skipping_ != limits.half && !limits.skip) {
      skipping_ = limits.half;
      changed = true;
    }
    if (changed) {
      why_ = "the player's settings";
      Clear(now);
      return true;
    }
    // how far apart they come: a drawn one that is late and the next that is not make two in time. (A load's long ones
    // count as late, no more.)
    double step = last_ >= 0.0 ? std::min((now - last_) * 1000.0, 100.0) : kFrame;
    if (step > kFrame)
      step = std::max(step - others, kFrame);
    wait = std::max(wait - others, 0.0);
    last_ = now;
    ++swaps_;
    drawn_ += drawn;
    own_ += drawn ? wait : 0.0;
    late_ += wait > kFrame + 0.4;
    sum_ += step;
    if (step > 3.0 * kFrame) {
      ++long_;
      long_sum_ += step;
    }
    // a second's worth; less when it is plain that they come late
    if (swaps_ < 60 && !(swaps_ >= 24 && sum_ > swaps_ * 21.0 && late_ * 2 > swaps_))
      return false;
    // (2026-12-26) one or two long ones are a hitch (a pipeline made, a file read), which comes whatever is drawn: a
    // raise that met one was taken back, for minutes
    if (long_ * 20 <= swaps_) {
      sum_ -= long_sum_ - long_ * kFrame;
      late_ -= std::min(late_, long_);
    }
    const double mean = sum_ / swaps_;                          // of a Swap
    const double apart = sum_ / std::max<uint32_t>(drawn_, 1);  // of a drawn frame
    const double share = double(late_) / swaps_, seconds = sum_ / 1000.0;
    const double own = own_ / std::max<uint32_t>(drawn_, 1);    // of the processor's, a drawn frame
    last_own_ = own;
    swaps_ = late_ = drawn_ = long_ = 0;
    sum_ = long_sum_ = own_ = 0.0;
    const double measured = gpu();
    if (now < quiet_until_)
      return false;  // what was changed is not in the numbers yet
    const bool known = measured > 0.0;
    const double cost = known ? std::min(measured, apart) : apart;
    if (known && measured < 1.5)
      return false;  // near-empty frames: a load, a black screen
    if (share > 0.2 && mean > kFrame + 0.3)
      return Late(now, limits, mean, apart, cost, known);
    slow_ = 0;
    if (!limits.fight)
      return false;
    // every other frame for the processor's sake, and now one that is drawn leaves it room, the frames a rollback runs
    // again and all: every frame, at what the GPU did before (if that does not hold, back, and longer until the next try)
    roomy_ = skipping_ && !limits.half && processor_ && own < 0.8 * kFrame && share < 0.15 ? roomy_ + seconds : 0.0;
    if (roomy_ >= std::max(4.0, settle_) && now >= next_raise_)
      return Raise(now, level_, false, "the processor has room for every frame");
    if (share < 0.06)
      return Fine(now, limits, seconds, cost, own, known);
    return false;
  }

private:
  double Budget(bool skipping) const { return skipping ? 2.0 * kFrame : kFrame; }

  // What the GPU would take at a level, by what it takes at this one.
  double At(const Limits &limits, double cost, int level) const {
    return cost * (kFixed + (1.0 - kFixed) * limits.pixels[level] / limits.pixels[level_]);
  }

  void Clear(double now) {
    quiet_until_ = now + 0.25;
    slow_ = 0;
    fine_ = roomy_ = 0.0;
  }

  bool Go(double now, int level, bool skipping, const char *why) {
    if (level == level_ && skipping == skipping_)
      return false;
    since_ = now;
    held_ = 0.0;
    level_ = level;
    skipping_ = skipping;
    why_ = why;
    Clear(now);
    return true;
  }

  bool Late(double now, const Limits &limits, double mean, double apart, double cost, bool known) {
    fine_ = 0.0;
    ++slow_;
    // (a GPU that holds the frames back never rests: Android's governor leaves one that waits for the processor some
    // time to spare, whatever its clock)
    const bool processor = known && cost < 0.9 * apart;
    // the last raise did not hold: back, and longer until the next one. (For the processor's sake after three windows, as
    // below: the frames a rollback runs again make one late now and then, and a raise that met them was taken back.)
    if (raised_at_ >= 0.0 && now - raised_at_ < 10.0 && (!processor || slow_ >= 3)) {
      raised_at_ = -1.0;
      wait_ = std::min(wait_ * 2.0, 900.0);
      next_raise_ = now + wait_;
      fell_ = false;
      processor_ = processor;
      return Go(now, before_level_, before_skipping_, "the last step up did not hold");
    }
    if (mean < 18.5 && slow_ < 2)
      return false;  // a little late: once more, to be sure
    if (processor) {
      // the processor's: fewer frames to draw are less work for two of its three threads; the pixels are none. (Not a
      // load's, whose frames are late whatever is drawn.)
      if (!limits.fight)
        return false;
      if (slow_ >= 3 && !skipping_ && limits.skip) {
        processor_ = true;
        return Go(now, level_, true, "the processor cannot draw them all");
      }
      if (slow_ >= 6 && level_ > 0 && limits.resolution)
        return Go(now, level_ - 1, skipping_, "still late");  // (or the GPU's times are not what they say)
      return false;
    }
    // a scene heavier than the rest (an X-Ray): what was there before it comes back sooner when it had held in a fight
    fell_ = held_ > 25.0;
    fell_level_ = level_;
    fell_skipping_ = skipping_;
    if (raised_at_ >= 0.0 || now - last_raise_ < 60.0)
      settle_ = std::min(settle_ * 2.0, 60.0);  // up and down with the scenes: slower to go up
    // the best there is room for, from the player's resolution down, then the same with every other frame
    int level = 0;
    const bool skipping = limits.skip || limits.half;
    for (int s = skipping_ ? 1 : 0; s <= int(skipping); ++s) {
      const int top = s == int(skipping_) ? level_ - 1 : limits.resolution ? limits.chosen : level_;
      const int bottom = limits.resolution ? 0 : level_;
      for (int l = top; l >= bottom; --l) {
        if (At(limits, cost, l) > Budget(s) * 0.86)
          continue;
        processor_ = processor_ && skipping_;
        return Go(now, l, s != 0, "the GPU cannot draw them in time");
      }
    }
    if (!limits.resolution)
      level = level_;
    processor_ = processor_ && skipping_;
    return Go(now, level, skipping, "the GPU cannot draw them in time: the least there is");
  }

  bool Fine(double now, const Limits &limits, double seconds, double cost, double own, bool known) {
    fine_ += seconds;
    held_ += seconds;
    if (raised_at_ >= 0.0 && now - raised_at_ > 30.0) {
      raised_at_ = -1.0;  // it held
      wait_ = std::max(20.0, wait_ * 0.5);
    }
    if (now - last_raise_ > 180.0 && now - since_ > 180.0)
      settle_ = 3.0;
    if (now < next_raise_ || (level_ == limits.chosen && (!skipping_ || limits.half)))
      return false;
    if (fell_) {
      if (fine_ < std::max(limits.steady ? 15.0 : 8.0, settle_))
        return false;
      fell_ = false;
      return Raise(now, std::min(fell_level_, limits.chosen), fell_skipping_, "back to what held before");
    }
    // the next better: every frame at the highest that fits, before every other frame at a higher one
    int level = std::min(level_ + 1, limits.chosen);
    bool skipping = skipping_;
    if (skipping_ && !limits.half && processor_) {
      // for the processor's sake: what the GPU has left says nothing of it (Frame's roomy_ does). Alone, a try now and then
      if (!limits.steady && fine_ >= wait_ && own < 0.95 * kFrame)
        return Raise(now, level_, false, "tried again");
      if (level == level_)
        return false;
    } else if (skipping_ && !limits.half) {
      const int bottom = limits.resolution ? 0 : level_;
      int every = bottom;
      for (int l = limits.resolution ? limits.chosen : level_; l > bottom && every == bottom; --l)
        if (known && At(limits, cost, l) < kFrame * 0.72)
          every = l;
      const bool room = known && At(limits, cost, every) < kFrame * 0.72;
      // (its frames could be there with the clock the GPU does not need now)
      if (room || level_ == limits.chosen || !limits.resolution ||
          (known && At(limits, cost, every) < kFrame * 1.3 && fine_ >= wait_ && !turn_)) {
        level = every;
        skipping = false;
      }
    }
    const double needs = At(limits, cost, level) / Budget(skipping);
    const bool sure = known && needs < (limits.steady ? 0.6 : 0.72);
    if (sure ? fine_ < settle_ : (limits.steady || fine_ < wait_ || (known && needs > 2.2)))
      return false;
    turn_ = !turn_;
    return Raise(now, level, skipping, sure ? "there is room for more" : "tried again");
  }

  bool Raise(double now, int level, bool skipping, const char *why) {
    before_level_ = level_;
    before_skipping_ = skipping_;
    raised_at_ = last_raise_ = now;
    next_raise_ = now + 4.0;
    return Go(now, level, skipping, why);
  }

  bool started_ = false;
  int level_ = 0;
  bool skipping_ = false;
  const char *why_ = "";
  uint32_t swaps_ = 0, late_ = 0, drawn_ = 0, long_ = 0, slow_ = 0;
  double sum_ = 0.0, long_sum_ = 0.0, own_ = 0.0, last_own_ = 0.0, last_ = -1.0;
  bool processor_ = false;
  double roomy_ = 0.0;        // seconds of windows with room in the processor for every frame
  double fine_ = 0.0;         // seconds of windows without late frames
  double quiet_until_ = 0.0;
  double wait_ = 20.0;        // of fine windows before a raise that may not hold
  double settle_ = 3.0;       // of them before one that will
  double next_raise_ = 0.0, raised_at_ = -1.0, last_raise_ = -1000.0;
  double since_ = 0.0;        // this level's
  double held_ = 0.0;         // seconds of a fight without late frames at it
  int before_level_ = 0, fell_level_ = 0;
  bool before_skipping_ = false, turn_ = false, fell_ = false, fell_skipping_ = false;
};

} // namespace sa2::renut
