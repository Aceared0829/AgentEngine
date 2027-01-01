#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

namespace AgentEngine
{
    /** 强类型只读字节视图。 */
    using FByteSpan = std::span<const std::byte>;

    /**
     * 强类型二进制容器。底层固定为 std::vector<std::byte>，
     * 避免与数字序列或字符串容器发生隐式混淆。
     */
    class FByteBuffer
    {
    public:
        using value_type = std::byte;
        using container_type = std::vector<std::byte>;
        using iterator = container_type::iterator;
        using const_iterator = container_type::const_iterator;

        FByteBuffer() = default;
        explicit FByteBuffer(std::size_t Size) : Storage(Size) {}
        explicit FByteBuffer(FByteSpan Bytes) : Storage(Bytes.begin(), Bytes.end()) {}
        explicit FByteBuffer(const container_type& Bytes) : Storage(Bytes) {}
        explicit FByteBuffer(container_type&& Bytes) noexcept : Storage(std::move(Bytes)) {}
        FByteBuffer(std::initializer_list<std::byte> Bytes) : Storage(Bytes) {}

        [[nodiscard]] std::size_t Size() const noexcept { return Storage.size(); }
        [[nodiscard]] std::size_t SizeBytes() const noexcept { return Storage.size(); }
        [[nodiscard]] bool Empty() const noexcept { return Storage.empty(); }
        [[nodiscard]] std::byte* Data() noexcept { return Storage.data(); }
        [[nodiscard]] const std::byte* Data() const noexcept { return Storage.data(); }
        [[nodiscard]] FByteSpan Span() const noexcept { return FByteSpan(Storage.data(), Storage.size()); }
        [[nodiscard]] std::span<std::byte> MutableSpan() noexcept
        {
            return std::span<std::byte>(Storage.data(), Storage.size());
        }

        [[nodiscard]] iterator begin() noexcept { return Storage.begin(); }
        [[nodiscard]] iterator end() noexcept { return Storage.end(); }
        [[nodiscard]] const_iterator begin() const noexcept { return Storage.begin(); }
        [[nodiscard]] const_iterator end() const noexcept { return Storage.end(); }
        [[nodiscard]] const_iterator cbegin() const noexcept { return Storage.cbegin(); }
        [[nodiscard]] const_iterator cend() const noexcept { return Storage.cend(); }

        [[nodiscard]] std::byte& operator[](std::size_t Index) noexcept { return Storage[Index]; }
        [[nodiscard]] const std::byte& operator[](std::size_t Index) const noexcept { return Storage[Index]; }

        void Resize(std::size_t Size) { Storage.resize(Size); }
        void Reserve(std::size_t Capacity) { Storage.reserve(Capacity); }
        void Clear() noexcept { Storage.clear(); }

        void Append(FByteSpan Bytes)
        {
            if (Bytes.empty())
                return;
            // 自追加（或与底层存储重叠）时，vector 扩容会让源区间失效；先拷贝到临时存储。
            const auto SourceBegin = reinterpret_cast<std::uintptr_t>(Bytes.data());
            const auto SourceEnd = SourceBegin + Bytes.size();
            const auto StorageBegin = reinterpret_cast<std::uintptr_t>(Storage.data());
            const auto StorageEnd = StorageBegin + Storage.size();
            const bool bOverlaps = !Storage.empty() && SourceBegin < StorageEnd &&
                                   SourceEnd > StorageBegin;
            if (bOverlaps)
            {
                const container_type Copy(Bytes.begin(), Bytes.end());
                Storage.insert(Storage.end(), Copy.begin(), Copy.end());
                return;
            }
            Storage.insert(Storage.end(), Bytes.begin(), Bytes.end());
        }

        void Append(const FByteBuffer& Bytes)
        {
            Append(Bytes.Span());
        }

        void PushBack(std::byte Value)
        {
            Storage.push_back(Value);
        }

        [[nodiscard]] const container_type& Vector() const noexcept { return Storage; }
        [[nodiscard]] container_type& Vector() noexcept { return Storage; }

        [[nodiscard]] bool operator==(const FByteBuffer&) const noexcept = default;

    private:
        container_type Storage;
    };
}
