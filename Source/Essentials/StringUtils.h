// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "BasicCore.h"
#include "Containers.h"
#include "SmartPointers.h"

FO_BEGIN_NAMESPACE

class strvex
{
public:
    constexpr strvex() noexcept = default;

    constexpr explicit strvex(const char* s) noexcept :
        _sv {s}
    {
    }

    constexpr explicit strvex(string_view s) noexcept :
        _sv {s}
    {
    }

    strvex(const strvex&) = delete;
    strvex(strvex&&) noexcept = delete;
    auto operator=(const strvex&) -> strvex& = delete;
    auto operator=(strvex&&) noexcept -> strvex& = delete;
    constexpr ~strvex() = default;

    constexpr operator string_view() const noexcept { return _sv; }

    constexpr auto operator==(const strvex& other) const noexcept -> bool { return _sv == other._sv; }
    constexpr auto operator==(string_view other) const noexcept -> bool { return _sv == other; }

    [[nodiscard]] auto strv() const noexcept -> string_view { return _sv; }
    [[nodiscard]] auto str() const noexcept -> string { return string(_sv); }

    [[nodiscard]] auto length() const noexcept -> size_t;
    [[nodiscard]] auto empty() const noexcept -> bool;
    [[nodiscard]] auto compare_ignore_case(string_view other) const noexcept -> bool;
    [[nodiscard]] auto compare_ignore_case_utf8(string_view other) const noexcept -> bool;
    [[nodiscard]] auto starts_with(char r) const noexcept -> bool;
    [[nodiscard]] auto starts_with(string_view r) const noexcept -> bool;
    [[nodiscard]] auto ends_with(char r) const noexcept -> bool;
    [[nodiscard]] auto ends_with(string_view r) const noexcept -> bool;
    [[nodiscard]] auto is_valid_utf8() const noexcept -> bool;
    [[nodiscard]] auto length_utf8() const noexcept -> size_t;

    [[nodiscard]] auto is_number() const noexcept -> bool;
    [[nodiscard]] auto is_non_finite_number() const noexcept -> bool;
    [[nodiscard]] auto is_explicit_bool() const noexcept -> bool;
    [[nodiscard]] auto to_int32() const noexcept -> int32_t;
    [[nodiscard]] auto to_uint32() const noexcept -> uint32_t;
    [[nodiscard]] auto to_int64() const noexcept -> int64_t;
    [[nodiscard]] auto to_float32() const noexcept -> float32_t;
    [[nodiscard]] auto to_float64() const noexcept -> float64_t;
    [[nodiscard]] auto to_bool() const noexcept -> bool;

    [[nodiscard]] auto split(char delimiter) const noexcept -> vector<string_view>;
    [[nodiscard]] auto split_to_int32(char delimiter) const noexcept -> vector<int32_t>;
    [[nodiscard]] auto tokenize() const noexcept -> vector<string_view>;

    auto substring_until(char separator) noexcept -> strvex&;
    auto substring_until(string_view separator) noexcept -> strvex&;
    auto substring_after(char separator) noexcept -> strvex&;
    auto substring_after(string_view separator) noexcept -> strvex&;
    auto trim() noexcept -> strvex&;
    auto trim(string_view chars) noexcept -> strvex&;
    auto ltrim(string_view chars) noexcept -> strvex&;
    auto rtrim(string_view chars) noexcept -> strvex&;

    auto extract_file_name() noexcept -> strvex&;
    auto erase_file_extension() noexcept -> strvex&; // Erase extension with dot

protected:
    string_view _sv {};
};
static_assert(!std::is_polymorphic_v<strvex>);

class strex : protected strvex
{
public:
    static constexpr size_t MAX_NUMBER_STRING_LENGTH {80};

    struct safe_format_tag
    {
    } static constexpr safe_format {};
    struct dynamic_format_tag
    {
    } static constexpr dynamic_format {};

    constexpr strex() noexcept = default;

    constexpr explicit strex(const char* s) noexcept :
        strvex(s)
    {
    }

    constexpr explicit strex(string_view s) noexcept :
        strvex(s)
    {
    }

    constexpr explicit strex(string&& s) noexcept :
        strvex(),
        _s {std::move(s)}
    {
        _sv = _s;
    }

    // Never switch to std::format / std::vformat: they return a std::allocator string, which bypasses
    // the safe_allocator out-of-memory contract and costs a copy into _s on every call
    template<typename... Args>
    explicit strex(std::format_string<Args...>&& format, Args&&... args) :
        strvex()
    {
        (void)std::format_to(std::back_inserter(_s), std::move(format), std::forward<Args>(args)...);
        _sv = _s;
    }

    template<typename... Args>
    explicit strex(safe_format_tag /*tag*/, std::format_string<Args...>&& format, Args&&... args) noexcept :
        strvex()
    {
        try {
            (void)std::format_to(std::back_inserter(_s), std::move(format), std::forward<Args>(args)...);
        }
        catch (const std::exception& ex) {
            break_into_debugger();

            try {
                // Formatting appends incrementally, so drop whatever partial output was produced
                _s.clear();
                _s.append("Format error: ");
                _s.append(ex.what());
            }
            catch (...) { // NOLINT(bugprone-empty-catch)
                // Bad alloc
            }
        }
        catch (...) {
            _s.clear();
        }

        _sv = _s;
    }

    // std::make_format_args binds its arguments as non-const lvalue references, so the pack is passed by
    // name rather than forwarded; forwarding turns a caller's temporary into an xvalue that cannot bind
    template<typename... Args>
    explicit strex(dynamic_format_tag /*tag*/, string_view format, Args&&... args) :
        strvex()
    {
        (void)std::vformat_to(std::back_inserter(_s), format, std::make_format_args(args...));
        _sv = _s;
    }

    strex(const strex&) = delete;
    strex(strex&&) noexcept = delete;
    auto operator=(const strex&) -> strex& = delete;
    auto operator=(strex&&) noexcept -> strex& = delete;
    constexpr ~strex() = default;

    operator string&&() noexcept;
    constexpr operator string_view() const noexcept FO_LIFETIME_BOUND { return _sv; }

    constexpr auto operator==(const strex& other) const noexcept -> bool { return _sv == other._sv; }
    constexpr auto operator==(string_view other) const noexcept -> bool { return _sv == other; }

    [[nodiscard]] auto c_str() noexcept FO_LIFETIME_BOUND -> const char*;
    [[nodiscard]] auto str() noexcept -> string&&;
    [[nodiscard]] auto strv() const noexcept FO_LIFETIME_BOUND -> string_view { return strvex::strv(); }

    [[nodiscard]] auto length() const noexcept -> size_t { return strvex::length(); }
    [[nodiscard]] auto empty() const noexcept -> bool { return strvex::empty(); }
    [[nodiscard]] auto compare_ignore_case(string_view other) const noexcept -> bool { return strvex::compare_ignore_case(other); }
    [[nodiscard]] auto compare_ignore_case_utf8(string_view other) const noexcept -> bool { return strvex::compare_ignore_case_utf8(other); }
    [[nodiscard]] auto starts_with(char r) const noexcept -> bool { return strvex::starts_with(r); }
    [[nodiscard]] auto starts_with(string_view r) const noexcept -> bool { return strvex::starts_with(r); }
    [[nodiscard]] auto ends_with(char r) const noexcept -> bool { return strvex::ends_with(r); }
    [[nodiscard]] auto ends_with(string_view r) const noexcept -> bool { return strvex::ends_with(r); }
    [[nodiscard]] auto is_valid_utf8() const noexcept -> bool { return strvex::is_valid_utf8(); }
    [[nodiscard]] auto length_utf8() const noexcept -> size_t { return strvex::length_utf8(); }

    [[nodiscard]] auto is_number() const noexcept -> bool { return strvex::is_number(); }
    [[nodiscard]] auto is_non_finite_number() const noexcept -> bool { return strvex::is_non_finite_number(); }
    [[nodiscard]] auto is_explicit_bool() const noexcept -> bool { return strvex::is_explicit_bool(); }
    [[nodiscard]] auto to_int32() const noexcept -> int32_t { return strvex::to_int32(); }
    [[nodiscard]] auto to_uint32() const noexcept -> uint32_t { return strvex::to_uint32(); }
    [[nodiscard]] auto to_int64() const noexcept -> int64_t { return strvex::to_int64(); }
    [[nodiscard]] auto to_float32() const noexcept -> float32_t { return strvex::to_float32(); }
    [[nodiscard]] auto to_float64() const noexcept -> float64_t { return strvex::to_float64(); }
    [[nodiscard]] auto to_bool() const noexcept -> bool { return strvex::to_bool(); }

    [[nodiscard]] auto split(char delimiter) const noexcept -> vector<string>;
    [[nodiscard]] auto split_to_int32(char delimiter) const noexcept -> vector<int32_t> { return strvex::split_to_int32(delimiter); }
    [[nodiscard]] auto tokenize() const noexcept -> vector<string>;

    auto substring_until(char separator) noexcept FO_LIFETIME_BOUND -> strex&;
    auto substring_until(string_view separator) noexcept FO_LIFETIME_BOUND -> strex&;
    auto substring_after(char separator) noexcept FO_LIFETIME_BOUND -> strex&;
    auto substring_after(string_view separator) noexcept FO_LIFETIME_BOUND -> strex&;
    auto trim() noexcept FO_LIFETIME_BOUND -> strex&;
    auto trim(string_view chars) noexcept FO_LIFETIME_BOUND -> strex&;
    auto ltrim(string_view chars) noexcept FO_LIFETIME_BOUND -> strex&;
    auto rtrim(string_view chars) noexcept FO_LIFETIME_BOUND -> strex&;

    auto erase(char what) noexcept FO_LIFETIME_BOUND -> strex&;
    auto erase(char begin, char end) noexcept FO_LIFETIME_BOUND -> strex&;
    auto replace(char from, char to) noexcept FO_LIFETIME_BOUND -> strex&;
    auto replace(char from1, char from2, char to) noexcept FO_LIFETIME_BOUND -> strex&;
    auto replace(string_view from, string_view to) noexcept FO_LIFETIME_BOUND -> strex&;
    auto lower() noexcept FO_LIFETIME_BOUND -> strex&;
    auto lower_utf8() noexcept FO_LIFETIME_BOUND -> strex&;
    auto upper() noexcept FO_LIFETIME_BOUND -> strex&;
    auto upper_utf8() noexcept FO_LIFETIME_BOUND -> strex&;
    auto assignVolatile(const volatile char* str, size_t len) noexcept FO_LIFETIME_BOUND -> strex&;
    auto join(const_span<string_view> parts) noexcept FO_LIFETIME_BOUND -> strex&;
    auto join(const_span<string> parts) noexcept FO_LIFETIME_BOUND -> strex&;

    auto format_path() noexcept FO_LIFETIME_BOUND -> strex&;
    auto extract_dir() noexcept FO_LIFETIME_BOUND -> strex&;
    auto extract_file_name() noexcept FO_LIFETIME_BOUND -> strex&;
    auto get_file_extension() noexcept FO_LIFETIME_BOUND -> strex&; // Extension without dot and lowered
    auto erase_file_extension() noexcept FO_LIFETIME_BOUND -> strex&; // Erase extension with dot
    auto change_file_name(string_view new_name) -> strex&;
    auto change_file_extension(string_view new_ext) noexcept FO_LIFETIME_BOUND -> strex&;
    auto combine_path(string_view path) noexcept FO_LIFETIME_BOUND -> strex&;
    auto normalize_path_slashes() noexcept FO_LIFETIME_BOUND -> strex&;
    auto normalize_line_endings() noexcept FO_LIFETIME_BOUND -> strex&;

#if FO_WINDOWS
    auto parse_wide_char(ptr<const wchar_t> str) noexcept FO_LIFETIME_BOUND -> strex&;
    [[nodiscard]] auto to_wide_char() const noexcept -> wstring;
#endif

private:
    void own_storage() noexcept;

    string _s {};
};
static_assert(!std::is_polymorphic_v<strex>);

namespace utf8
{
    [[nodiscard]] auto is_valid(uint32_t ucs) noexcept -> bool;
    [[nodiscard]] auto decode_str_nt_len(ptr<const char> str) noexcept -> size_t;
    [[nodiscard]] auto decode(ptr<const char> str, size_t& length) noexcept -> uint32_t;
    [[nodiscard]] auto encode(uint32_t ucs, char (&buf)[4]) noexcept -> size_t;
    [[nodiscard]] auto lower(uint32_t ucs) noexcept -> uint32_t;
    [[nodiscard]] auto upper(uint32_t ucs) noexcept -> uint32_t;
}

FO_END_NAMESPACE

template<>
struct std::formatter<FO_NAMESPACE strvex> : formatter<FO_NAMESPACE string_view>
{
    template<typename FormatContext>
    auto format(const FO_NAMESPACE strvex& value, FormatContext& ctx) const
    {
        return formatter<FO_NAMESPACE string_view>::format(value.strv(), ctx);
    }
};

template<>
struct std::formatter<FO_NAMESPACE strex> : formatter<FO_NAMESPACE string_view>
{
    template<typename FormatContext>
    auto format(const FO_NAMESPACE strex& value, FormatContext& ctx) const
    {
        return formatter<FO_NAMESPACE string_view>::format(value.strv(), ctx);
    }
};
