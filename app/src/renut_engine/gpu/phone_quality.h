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
 * And a processor near its limit (2026-12-27, a heavy stage) loses a frame in sixty for some seconds, which nobody sees;
 * the picture halved for it, everybody does. So for the processor's sake it goes by the time the game has lost lately
 * (behind_), not by late frames alone. What the processor would do with every frame cannot be read off either: a phone
 * lowers its clock until the work takes four fifths of the time there is. So it is tried, less and less often. And any
 * halving after which the game loses as much as before is undone: the game's own work is the same in a frame that is not
 * drawn, and a processor with half the work may slow down until it takes longer than it did.
 *
 * Only numbers come in and go out: tools/android/quality_sim plays phones of every kind against it.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sa2::renut {

class PhoneQuality {
public:
  static constexpr double kFrame = 1000.0 / 60.0;
  static constexpr double kFixed = 0.25;  // of the GPU's time, what the resolution does not change (the vertices)
  // ms the game may lose, the last seconds counting more (kLately), before the picture is halved for the processor: 1.5 %
  // slower for good (what another machine online makes up for), 5 % for seven seconds
  static constexpr double kBehind = 300.0, kLately = 20.0;

  struct Limits {
    int chosen = 0;             // the player's resolution, a level (0 the lowest)
    const double *pixels = nullptr;  // each level's
    bool resolution = true;     // mk9_dynamic_resolution
    bool skip = true;           // mk9_draw_mode auto
    bool half = false;          // mk9_draw_mode half: every other frame whatever happens
    bool fight = true;          // in a fight
    bool steady = false;        // against somebody online: nothing the GPU may not hold is tried
  };

  // What was measured since the last time: the median of the frames the GPU drew (ms; 0: it does not know), and how long
  // the thread that makes its commands worked for a drawn frame (ms, on average; 0: not known).
  struct Measured {
    double gpu = 0.0, commands = 0.0;
  };

  int level() const { return level_; }
  bool skipping() const { return skipping_; }
  bool processor() const { return processor_; }  // every other frame is for the processor's sake, not the GPU's
  const char *why() const { return why_; }
  double own() const { return last_own_; }  // ms a drawn frame took the slower of the processor's threads, in the last window
  double mean() const { return last_mean_; }  // ms from a Swap to the next, in it

  void Start(int level, bool skipping, bool processor = false) {
    *this = PhoneQuality{};
    level_ = full_level_ = level;
    skipping_ = skipping;
    processor_ = processor;
    started_ = true;
  }

  // The Swaps from the last one to this one say nothing (a fight online being set up), nor do those right after it.
  void Pause(double now) {
    swaps_ = late_ = drawn_ = long_ = slow_ = 0;
    sum_ = long_sum_ = own_ = behind_ = late_lost_ = late_time_ = 0.0;
    last_ = -1.0;
    quiet_until_ = std::max(quiet_until_, now + 0.5);
  }

  // One Swap, at 'now' (seconds). wait: from the last one's release to this one (ms), others: how much of it the game
  // waited for other players; drawn: that frame was. measure: a function that gives what was measured since it was last
  // called, told how many frames were drawn. True: level() or skipping() changed.
  template <typename Measure>
  bool Frame(double now, double wait, double others, bool drawn, const Limits &limits, Measure &&measure) {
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
    const double lost = sum_ - swaps_ * kFrame;                 // of the game's 60 a second (less than 0: made up)
    const Measured last = measure(drawn_);
    const double measured = last.gpu;
    // (its two threads work at the same time)
    const double busy = std::max(own, last.commands);
    last_own_ = busy;
    last_mean_ = mean;
    swaps_ = late_ = drawn_ = long_ = 0;
    sum_ = long_sum_ = own_ = 0.0;
    if (now < quiet_until_)
      return false;  // what was changed is not in the numbers yet
    const bool known = measured > 0.0;
    const double cost = known ? std::min(measured, apart) : apart;
    if (known && measured < 1.5)
      return false;  // near-empty frames: a load, a black screen
    behind_ = limits.fight ? std::max(0.0, behind_ * std::exp(-seconds / kLately) + lost) : 0.0;
    // did halving it help? (once, after some seconds of it)
    if (skipping_ && !limits.half && limits.fight && halved_ >= 0.0) {
      halved_ += seconds;
      halved_lost_ += lost;
      if (halved_ >= 3.0) {
        // (worth it when the game is at its speed, or at least a twentieth nearer to it)
        const double rate = halved_lost_ / (halved_ * 1000.0);
        const bool helped = rate < 0.015 || rate < (full_rate_ >= 0.0 ? full_rate_ - 0.05 : 0.05);
        halved_ = -1.0;
        if (helped) {
          vain_ = 60.0;
        } else {
          half_rate_ = rate;
          no_half_until_ = now + vain_;
          vain_ = std::min(vain_ * 2.0, 900.0);
          processor_ = false;
          return Go(now, full_level_, false, "every other frame did not help");
        }
      }
    }
    if (share > 0.2 && mean > kFrame + 0.3) {
      late_lost_ += lost;
      late_time_ += seconds;
      return Late(now, limits, mean, apart, cost, known);
    }
    slow_ = 0;
    late_lost_ = late_time_ = 0.0;
    if (!limits.fight)
      return false;
    // every other frame for the processor's sake, and now one that is drawn leaves it room, the frames a rollback runs
    // again and all: every frame, at what the GPU did before (if that does not hold, back, and longer until the next try)
    roomy_ = skipping_ && !limits.half && processor_ && busy < 0.86 * kFrame && share < 0.15 ? roomy_ + seconds : 0.0;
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
    fine_ = roomy_ = behind_ = late_lost_ = late_time_ = 0.0;
  }

  // Every other frame, after a time when that did not help: later, or now that every frame turned out worse.
  bool MayHalve(double now) const {
    return now >= no_half_until_ || (late_time_ >= 3.0 && late_lost_ / (late_time_ * 1000.0) > half_rate_ + 0.05);
  }

  bool Go(double now, int level, bool skipping, const char *why) {
    if (level == level_ && skipping == skipping_)
      return false;
    since_ = now;
    held_ = 0.0;
    if (skipping && !skipping_) {
      halved_ = halved_lost_ = 0.0;
      full_rate_ = late_time_ > 0.0 ? late_lost_ / (late_time_ * 1000.0) : -1.0;
      full_level_ = level_;
    } else if (skipping && halved_ > 0.0) {
      halved_ = halved_lost_ = 0.0;  // (at another resolution: from here)
    }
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
    const bool behind = slow_ >= 2 && behind_ >= kBehind;
    // the last raise did not hold: back, and longer until the next one
    if (raised_at_ >= 0.0 && now - raised_at_ < 10.0 && (!processor || behind)) {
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
      if (behind && !skipping_ && limits.skip && MayHalve(now)) {
        processor_ = true;
        if (now - last_raise_ < 60.0) {
          settle_ = std::min(settle_ * 2.0, 60.0);
          wait_ = std::min(wait_ * 2.0, 900.0);
        }
        return Go(now, level_, true, "the processor cannot draw them all");
      }
      // (halved, which helped, and still late: the GPU's times may not be what they say. When halving does not help, fewer
      // pixels will not either)
      if (behind && slow_ >= 6 && (skipping_ || !limits.skip) && level_ > 0 && limits.resolution)
        return Go(now, level_ - 1, skipping_, "still late");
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
    const bool skipping = skipping_ || limits.half || (limits.skip && MayHalve(now));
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
      // for the processor's sake: what the GPU has left says nothing of it. Frame's roomy_ does when there is a lot; if not,
      // a try now and then
      if (fine_ >= wait_ && own < 0.95 * kFrame)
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
  double sum_ = 0.0, long_sum_ = 0.0, own_ = 0.0, last_own_ = 0.0, last_mean_ = kFrame, last_ = -1.0;
  double behind_ = 0.0;       // ms the game has lost lately (kLately)
  double late_lost_ = 0.0, late_time_ = 0.0;  // what the late windows in a row lost (ms), and how long they took (s)
  double halved_ = 0.0, halved_lost_ = 0.0;   // the same of the first seconds halved; -1: looked at
  double full_rate_ = -1.0;   // the share of its time the game was losing before that (-1: not known), at this level
  int full_level_ = 0;
  double half_rate_ = 0.0;    // the same with every other frame, the last time that did not help
  double no_half_until_ = 0.0, vain_ = 60.0;  // halving did not help: no more of it until then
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
