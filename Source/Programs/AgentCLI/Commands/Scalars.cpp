#include "Scalars.h"

#include <cmath>
#include <limits>

int Demo::Add(int Left, int Right)
{
    return Left + Right;
}

bool Demo::Negate(bool Value)
{
    return !Value;
}

double Demo::Scale(double Value, double Factor)
{
    return Value * Factor;
}

bool Demo::LongDefault(long double Value)
{
    return std::isfinite(Value) && Value > static_cast<long double>(std::numeric_limits<double>::max());
}

Demo::Mode Demo::ModeByName(Mode Value)
{
    return Value;
}

std::expected<int, std::string> Demo::Positive(int Value)
{
    if (Value < 0)
        return std::unexpected("Value must be non-negative");
    return Value;
}

std::expected<Demo::Mode, std::string> Demo::ExpectedMode(Mode Value)
{
    return Value;
}

std::string Demo::Repeat(const std::string& Text, int Count)
{
    std::string Result;
    for (int Index = 0; Index < Count; ++Index)
        Result += Text;
    return Result;
}

Demo::Mode Demo::DefaultMode(Mode Value)
{
    return Value;
}

Demo::Mode Demo::ModeRef(const Mode& Value)
{
    return Value;
}

int Demo::AddRef(const int& Left, const int& Right)
{
    return Left + Right;
}
