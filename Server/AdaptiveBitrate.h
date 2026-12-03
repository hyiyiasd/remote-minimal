#pragma once
#include <algorithm>

// One observation per feedback interval. Keep a baseline for the route's normal
// delay, reduce the target quickly when video backs up, and recover gradually.
class AdaptiveBitrate
{
public:
    void Reset(unsigned ceiling)
    {
        ceiling_ = ceiling;
        floor_ = (std::min)(ceiling, 750000u);
        target_ = (std::min)(ceiling, (std::max)(1000000u, ceiling * 2 / 3));
        haveBaseline_ = false;
        baseline_ = stableCount_ = elevatedCount_ = 0;
    }

    void Observe(unsigned delayMs, bool stalled)
    {
        if (!haveBaseline_ || delayMs < baseline_)
        {
            baseline_ = delayMs;
            haveBaseline_ = true;
        }
        const auto extra = delayMs - baseline_;
        if (stalled || extra >= 110)
        {
            target_ = (std::max)(floor_, target_ * 3 / 4);
            stableCount_ = elevatedCount_ = 0;
        }
        else if (extra >= 45)
        {
            stableCount_ = 0;
            if (++elevatedCount_ >= 2)
            {
                target_ = (std::max)(floor_, target_ * 85 / 100);
                elevatedCount_ = 0;
            }
        }
        else
        {
            elevatedCount_ = 0;
            if (extra <= 25 && ++stableCount_ >= 5)
            {
                target_ = (std::min)(ceiling_, target_ + (std::max)(250000u, target_ / 8));
                stableCount_ = 0;
            }
            else if (extra > 25)
                stableCount_ = 0;
        }
    }

    unsigned Target() const { return target_; }

private:
    unsigned ceiling_ = 0, floor_ = 0, target_ = 0;
    unsigned baseline_ = 0, stableCount_ = 0, elevatedCount_ = 0;
    bool haveBaseline_ = false;
};
