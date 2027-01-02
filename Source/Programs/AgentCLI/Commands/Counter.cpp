#include "Counter.h"

#include <algorithm>
#include <limits>

namespace
{
    int Counter = 0;

    int ClampToInt(long long Value)
    {
        return static_cast<int>(std::clamp<long long>(
            Value, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    }
}

int Demo::IncrementCounter(int Delta)
{
    Counter = ClampToInt(static_cast<long long>(Counter) + Delta);
    return Counter;
}

int Demo::GetCounter(int Scale)
{
    return ClampToInt(static_cast<long long>(Counter) * Scale);
}
