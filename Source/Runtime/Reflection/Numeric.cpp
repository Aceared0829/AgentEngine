#include "Bindings.h"

#include <cmath>
#include <limits>

namespace AgentEngine::Detail
{
    /** 浮点转整数前先检查半开区间。最大整数转成浮点可能向上舍入，不能直接用作闭区间上界。 */
    template<class Integer, class Float>
    static bool FitsInteger(Float Value)
    {
        constexpr int Digits = std::numeric_limits<Integer>::digits;
        const Float Limit = std::ldexp(Float{1}, Digits);
        const Float Minimum = std::is_signed_v<Integer> ? -Limit : Float{0};
        return Value >= Minimum && Value < Limit && std::trunc(Value) == Value;
    }

    template<class To, class From>
    static std::any Convert(From Value)
    {
        if constexpr (std::is_floating_point_v<From>)
        {
            if (!std::isfinite(Value))
                return {};
        }
        if constexpr (std::is_integral_v<To>)
        {
            if constexpr (std::is_integral_v<From>)
            {
                if (!std::in_range<To>(Value))
                    return {};
            }
            else if (!FitsInteger<To>(Value))
                return {};
        }
        else
        {
            if constexpr (std::is_floating_point_v<From>)
            {
                if (std::abs(Value) > std::numeric_limits<To>::max())
                    return {};
            }
            const To Rounded = static_cast<To>(Value);
            if constexpr (std::is_integral_v<From>)
            {
                if (!FitsInteger<From>(Rounded))
                    return {};
            }
            if (static_cast<From>(Rounded) != Value)
                return {};
        }
        return static_cast<To>(Value);
    }

    // 仅允许数值类型参与转换，排除布尔值、枚举、对象指针和引用包装器。
    template<class... Numbers>
    struct NumericTypes
    {
        template<class From>
        static std::any To(const From& Value, std::type_index Target)
        {
            std::any Result;
            ((Target == typeid(Numbers) && (Result = Convert<Numbers>(Value), true)) || ...);
            return Result;
        }

        static std::any Try(const std::any& Value, std::type_index Target)
        {
            std::any Result;
            ((Value.type() == typeid(Numbers) &&
              (Result = To(*std::any_cast<Numbers>(&Value), Target), true)) || ...);
            return Result;
        }
    };

    std::any ConvertNumber(const std::any& Input, std::type_index Target)
    {
        return NumericTypes<signed char, unsigned char, short, unsigned short, int, unsigned,
                            long, unsigned long, long long, unsigned long long,
                            float, double, long double>::Try(Input, Target);
    }
}
