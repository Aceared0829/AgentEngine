#include "Scalars.h"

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
