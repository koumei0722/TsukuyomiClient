#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <compare>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <istream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace tsukuyomi {
template<bool Ordered> class BasicJson;
using Json = BasicJson<false>;
using OrderedJson = BasicJson<true>;

namespace json_detail {
class Exception : public std::exception {
    std::string message_;
public:
    const int id;
    Exception(const char* kind, int code, std::string message)
        : message_("[json.exception." + std::string(kind) + "." + std::to_string(code) + "] " + message), id(code) {}
    const char* what() const noexcept override { return message_.c_str(); }
};
#define TSUKUYOMI_JSON_EXCEPTION(Name) \
    struct Name : Exception { Name(int code, std::string message) : Exception(#Name, code, std::move(message)) {} }
TSUKUYOMI_JSON_EXCEPTION(parse_error);
TSUKUYOMI_JSON_EXCEPTION(type_error);
TSUKUYOMI_JSON_EXCEPTION(out_of_range);
TSUKUYOMI_JSON_EXCEPTION(invalid_iterator);
#undef TSUKUYOMI_JSON_EXCEPTION

template<class J> class Ref {
    J owned_;
    const J* ref_ = nullptr;
public:
    Ref(const J& value) : ref_(&value) {}
    Ref(J&& value) : owned_(std::move(value)) {}
    Ref(std::initializer_list<Ref> values) : owned_(values) {}
    template<class T> requires (!std::same_as<std::remove_cvref_t<T>, Ref> && std::constructible_from<J, T>)
    Ref(T&& value) : owned_(std::forward<T>(value)) {}
    const J& value() const { return ref_ ? *ref_ : owned_; }
};
template<class It> struct Item {
    std::string first;
    It position;
    const std::string& key() const { return first; }
    decltype(auto) value() const { return *position; }
    template<std::size_t I> decltype(auto) get() const { if constexpr (I == 0) return (first); else return value(); }
};
}

template<bool Ordered> class BasicJson {
public:
    using exception = json_detail::Exception;
    using parse_error = json_detail::parse_error;
    using type_error = json_detail::type_error;
    using out_of_range = json_detail::out_of_range;
    using invalid_iterator = json_detail::invalid_iterator;
    enum class error_handler_t { strict, replace, ignore };
    using array_t = std::vector<BasicJson>;
    using object_t = std::conditional_t<Ordered, std::vector<std::pair<std::string, BasicJson>>,
        std::map<std::string, BasicJson, std::less<>>>;
    using initializer_list_t = std::initializer_list<json_detail::Ref<BasicJson>>;
private:
    enum class Kind : unsigned char { null, object, array, string, boolean, integer, unsigned_integer, floating, discarded };
    Kind kind_ = Kind::null;
    union Data {
        object_t* object;
        array_t* array;
        std::string* string;
        bool boolean;
        std::int64_t integer;
        std::uint64_t unsigned_integer;
        double floating;
        Data() : unsigned_integer(0) {}
    } data_;
    void destroy() noexcept;
    void copy(const BasicJson& other);
    void requireObject(int code);
    void requireArray(int code);
    static const BasicJson& nullValue() { static const BasicJson value; return value; }
    auto objectFind(std::string_view key) const {
        if constexpr (Ordered) return std::find_if(data_.object->begin(), data_.object->end(),
            [key](const auto& pair) { return pair.first == key; });
        else return data_.object->find(key);
    }
public:
    BasicJson() noexcept = default;
    BasicJson(std::nullptr_t) noexcept {}
    BasicJson(bool value) noexcept { kind_ = Kind::boolean; data_.boolean = value; }
    template<std::integral T> requires (!std::same_as<T, bool>)
    BasicJson(T value) noexcept {
        if constexpr (std::is_signed_v<T>) { kind_ = Kind::integer; data_.integer = static_cast<std::int64_t>(value); }
        else { kind_ = Kind::unsigned_integer; data_.unsigned_integer = static_cast<std::uint64_t>(value); }
    }
    template<std::floating_point T> BasicJson(T value) noexcept { kind_ = Kind::floating; data_.floating = static_cast<double>(value); }
    BasicJson(std::string value) { data_.string = new std::string(std::move(value)); kind_ = Kind::string; }
    BasicJson(std::string_view value) : BasicJson(std::string(value)) {}
    BasicJson(const char* value) : BasicJson(std::string(value)) {}
    BasicJson(initializer_list_t values);
    template<class T, std::size_t N> requires (!std::same_as<std::remove_cv_t<T>, char>)
    BasicJson(const T (&values)[N]) : BasicJson(array()) {
        data_.array->reserve(N); for (const auto& value : values) data_.array->emplace_back(value);
    }
    template<class T, std::size_t N> BasicJson(const std::array<T, N>& values) : BasicJson(array()) {
        data_.array->reserve(N); for (const auto& value : values) data_.array->emplace_back(value);
    }
    template<class T, class Alloc> BasicJson(const std::vector<T, Alloc>& values) : BasicJson(array()) {
        data_.array->reserve(values.size()); for (const auto& value : values) data_.array->emplace_back(value);
    }
    template<class T, class Compare, class Alloc> BasicJson(const std::map<std::string, T, Compare, Alloc>& values) : BasicJson(object()) {
        for (const auto& [key, value] : values) (*this)[key] = value;
    }
    template<class T, class Compare, class Alloc> BasicJson(const std::set<T, Compare, Alloc>& values) : BasicJson(array()) {
        data_.array->reserve(values.size()); for (const auto& value : values) data_.array->emplace_back(value);
    }
    BasicJson(const BasicJson& other) { copy(other); }
    BasicJson(BasicJson&& other) noexcept : kind_(other.kind_), data_(other.data_) { other.kind_ = Kind::null; }
    ~BasicJson() { destroy(); }
    BasicJson& operator=(BasicJson other) noexcept { swap(other); return *this; }
    void swap(BasicJson& other) noexcept { std::swap(kind_, other.kind_); std::swap(data_, other.data_); }
    static BasicJson object(initializer_list_t values = {});
    static BasicJson array(initializer_list_t values = {});
    bool is_null() const noexcept { return kind_ == Kind::null; }
    bool is_object() const noexcept { return kind_ == Kind::object; }
    bool is_array() const noexcept { return kind_ == Kind::array; }
    bool is_structured() const noexcept { return is_object() || is_array(); }
    bool is_string() const noexcept { return kind_ == Kind::string; }
    bool is_boolean() const noexcept { return kind_ == Kind::boolean; }
    bool is_number_integer() const noexcept { return kind_ == Kind::integer || kind_ == Kind::unsigned_integer; }
    bool is_number_unsigned() const noexcept { return kind_ == Kind::unsigned_integer; }
    bool is_number_float() const noexcept { return kind_ == Kind::floating; }
    bool is_number() const noexcept { return is_number_integer() || is_number_float(); }
    bool is_discarded() const noexcept { return kind_ == Kind::discarded; }
    std::size_t size() const noexcept;
    bool empty() const noexcept { return size() == 0; }
    template<class T> T get() const {
        if constexpr (std::same_as<T, BasicJson>) return *this;
        else {
            if constexpr (std::same_as<T, std::string>) {
                if (is_string()) return *data_.string;
            } else if constexpr (std::same_as<T, bool>) {
                if (is_boolean()) return data_.boolean;
            } else if constexpr (std::is_arithmetic_v<T>) {
                if (is_boolean()) return static_cast<T>(data_.boolean);
                if (kind_ == Kind::integer) return static_cast<T>(data_.integer);
                if (kind_ == Kind::unsigned_integer) return static_cast<T>(data_.unsigned_integer);
                if (is_number_float()) return static_cast<T>(data_.floating);
            } else {
                static_assert(!sizeof(T));
            }
            throw type_error(302, "incompatible value type");
        }
    }
    template<class T> T get_ref() const {
        static_assert(std::same_as<T, const std::string&>);
        if (!is_string()) throw type_error(303, "string reference required");
        return *data_.string;
    }
    template<class T> requires ((std::is_arithmetic_v<T> && !std::same_as<T, char>) || std::same_as<T, std::string>)
    operator T() const { return get<T>(); }
    BasicJson& operator[](std::string_view key);
    const BasicJson& operator[](std::string_view key) const;
    BasicJson& operator[](const char* key) { return (*this)[std::string_view(key)]; }
    const BasicJson& operator[](const char* key) const { return (*this)[std::string_view(key)]; }
    template<std::integral T> BasicJson& operator[](T index) { return indexAt(static_cast<std::size_t>(index)); }
    template<std::integral T> const BasicJson& operator[](T index) const { return indexAt(static_cast<std::size_t>(index)); }
    BasicJson& indexAt(std::size_t index);
    const BasicJson& indexAt(std::size_t index) const;
    BasicJson& at(std::string_view key);
    const BasicJson& at(std::string_view key) const;
    BasicJson& at(std::size_t index);
    const BasicJson& at(std::size_t index) const;
    template<class T> auto value(std::string_view key, T defaultValue) const {
        using R = std::conditional_t<std::is_convertible_v<T, const char*>, std::string, T>;
        if (!is_object()) throw type_error(306, "value requires object");
        auto it = objectFind(key);
        return it == data_.object->end() ? R(defaultValue) : it->second.template get<R>();
    }
    bool contains(std::string_view key) const { return is_object() && objectFind(key) != data_.object->end(); }
    std::size_t erase(std::string_view key);
    void update(const BasicJson& other);
    void push_back(BasicJson value) { requireArray(308); data_.array->push_back(std::move(value)); }
    template<class... Args> BasicJson& emplace_back(Args&&... args) {
        requireArray(311); return data_.array->emplace_back(std::forward<Args>(args)...);
    }

    template<bool Const> class Iter {
        using Owner = std::conditional_t<Const, const BasicJson, BasicJson>;
        Owner* owner_ = nullptr;
        std::size_t index_ = 0;
        using MapIter = std::conditional_t<Const, typename object_t::const_iterator, typename object_t::iterator>;
        MapIter object_{};
        friend class BasicJson;
        template<bool> friend class Iter;
        Iter(Owner* owner, bool end) : owner_(owner), index_(end ? owner->size() : 0) {
            if (owner->is_object()) object_ = end ? owner->data_.object->end() : owner->data_.object->begin();
        }
    public:
        using value_type = BasicJson;
        using difference_type = std::ptrdiff_t;
        using reference = std::conditional_t<Const, const BasicJson&, BasicJson&>;
        using pointer = std::conditional_t<Const, const BasicJson*, BasicJson*>;
        using iterator_category = std::bidirectional_iterator_tag;
        Iter() = default;
        template<bool C = Const> requires C
        Iter(const Iter<false>& other) : owner_(other.owner_), index_(other.index_), object_(other.object_) {}
        reference operator*() const {
            if (owner_->is_object()) return object_->second;
            if (owner_->is_array()) return (*owner_->data_.array)[index_];
            return *owner_;
        }
        pointer operator->() const { return &**this; }
        reference value() const { return **this; }
        const std::string& key() const {
            if (!owner_->is_object()) throw invalid_iterator(207, "key requires object iterator");
            return object_->first;
        }
        Iter& operator++() { if (owner_->is_object()) ++object_; else ++index_; return *this; }
        Iter operator++(int) { auto old = *this; ++*this; return old; }
        Iter& operator--() { if (owner_->is_object()) --object_; else --index_; return *this; }
        Iter operator--(int) { auto old = *this; --*this; return old; }
        Iter& operator+=(difference_type offset) {
            if (owner_->is_object()) throw invalid_iterator(209, "object iterator cannot seek");
            index_ = static_cast<std::size_t>(static_cast<difference_type>(index_) + offset); return *this;
        }
        Iter& operator-=(difference_type offset) { return *this += -offset; }
        Iter operator+(difference_type offset) const { auto result = *this; result += offset; return result; }
        Iter operator-(difference_type offset) const { auto result = *this; result -= offset; return result; }
        template<bool C> bool operator==(const Iter<C>& other) const {
            if (owner_ != other.owner_) return false;
            return owner_ && owner_->is_object() ? object_ == other.object_ : index_ == other.index_;
        }
    };
    using iterator = Iter<false>;
    using const_iterator = Iter<true>;
    iterator begin() { return iterator(this, false); }
    iterator end() { return iterator(this, true); }
    const_iterator begin() const { return const_iterator(this, false); }
    const_iterator end() const { return const_iterator(this, true); }
    const_iterator cbegin() const { return begin(); }
    const_iterator cend() const { return end(); }
    iterator find(std::string_view key) { auto it = end(); if (is_object()) it.object_ = objectFind(key); return it; }
    const_iterator find(std::string_view key) const { auto it = end(); if (is_object()) it.object_ = objectFind(key); return it; }
    iterator erase(iterator it) {
        if (it.owner_ != this) throw invalid_iterator(202, "iterator belongs to another value");
        if (is_object()) it.object_ = data_.object->erase(it.object_);
        else if (is_array()) data_.array->erase(data_.array->begin() + static_cast<std::ptrdiff_t>(it.index_));
        else { *this = nullptr; it = end(); }
        return it;
    }
    iterator insert(const_iterator position, BasicJson value) {
        if (!is_array()) throw type_error(309, "insert requires array");
        if (position.owner_ != this) throw invalid_iterator(202, "iterator belongs to another value");
        data_.array->insert(data_.array->begin() + static_cast<std::ptrdiff_t>(position.index_), std::move(value));
        auto result = begin(); result.index_ = position.index_; return result;
    }
    iterator insert(const_iterator position, const_iterator first, const_iterator last) {
        if (!is_array()) throw type_error(309, "insert requires array");
        if (position.owner_ != this) throw invalid_iterator(202, "iterator belongs to another value");
        if (first.owner_ != last.owner_) throw invalid_iterator(210, "range belongs to different values");
        if (first.owner_ == this) throw invalid_iterator(211, "cannot insert own range");
        data_.array->insert(data_.array->begin() + static_cast<std::ptrdiff_t>(position.index_), first, last);
        auto result = begin(); result.index_ = position.index_; return result;
    }
    BasicJson& front() { return *begin(); }
    const BasicJson& front() const { return *begin(); }
    BasicJson& back() { return *--end(); }
    const BasicJson& back() const { return *--end(); }
    template<class It> class Items {
        It begin_, end_;
        class Cursor {
            It it_;
            std::size_t index_ = 0;
            bool object_;
            mutable json_detail::Item<It> item_;
        public:
            Cursor(It it, bool object) : it_(it), object_(object), item_{ {}, it } {}
            Cursor& operator++() { ++it_; ++index_; return *this; }
            bool operator==(const Cursor& other) const { return it_ == other.it_; }
            auto& operator*() const {
                item_.first = object_ ? it_.key() : (it_.owner_->is_array() ? std::to_string(index_) : std::string{});
                item_.position = it_; return item_;
            }
        };
        bool object_;
    public:
        Items(It first, It last, bool object) : begin_(first), end_(last), object_(object) {}
        auto begin() const { return Cursor(begin_, object_); }
        auto end() const { return Cursor(end_, object_); }
    };
    auto items() { return Items(begin(), end(), is_object()); }
    auto items() const { return Items(begin(), end(), is_object()); }
    bool operator==(const BasicJson& other) const;
    bool operator!=(const BasicJson& other) const { return !is_discarded() && !other.is_discarded() && !(*this == other); }
    std::partial_ordering operator<=>(const BasicJson& other) const;
    template<class T> requires (!std::same_as<std::remove_cvref_t<T>, BasicJson> && std::constructible_from<BasicJson, T>)
    bool operator==(const T& other) const { return *this == BasicJson(other); }
    template<class T> requires (!std::same_as<std::remove_cvref_t<T>, BasicJson> && std::constructible_from<BasicJson, T>)
    bool operator!=(const T& other) const { return *this != BasicJson(other); }
    template<class T> requires (!std::same_as<std::remove_cvref_t<T>, BasicJson> && std::constructible_from<BasicJson, T>)
    friend bool operator==(const T& left, const BasicJson& right) { return BasicJson(left) == right; }
    template<class T> requires (!std::same_as<std::remove_cvref_t<T>, BasicJson> && std::constructible_from<BasicJson, T>)
    friend bool operator!=(const T& left, const BasicJson& right) { return BasicJson(left) != right; }
    friend std::istream& operator>>(std::istream& input, BasicJson& value) { value = parse(input); return input; }
    std::string dump(int indent = -1, char indentChar = ' ', bool ensureAscii = false,
        error_handler_t handler = error_handler_t::strict) const;
    static BasicJson parse(std::string_view text, std::nullptr_t = nullptr, bool allowExceptions = true, bool ignoreComments = false);
    static BasicJson parse(const std::string& text, std::nullptr_t callback = nullptr, bool allowExceptions = true, bool ignoreComments = false) {
        return parse(std::string_view(text), callback, allowExceptions, ignoreComments);
    }
    static BasicJson parse(const char* text, std::nullptr_t callback = nullptr, bool allowExceptions = true, bool ignoreComments = false) {
        return parse(std::string_view(text), callback, allowExceptions, ignoreComments);
    }
    static BasicJson parse(std::istream& input, std::nullptr_t callback = nullptr, bool allowExceptions = true, bool ignoreComments = false) {
        const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        return parse(text, callback, allowExceptions, ignoreComments);
    }
    template<class T, class Alloc> static BasicJson parse(const std::vector<T, Alloc>& input, std::nullptr_t callback = nullptr,
        bool allowExceptions = true, bool ignoreComments = false) {
        return parse(input.begin(), input.end(), callback, allowExceptions, ignoreComments);
    }
    template<class It> static BasicJson parse(It first, It last, std::nullptr_t callback = nullptr,
        bool allowExceptions = true, bool ignoreComments = false) {
        return parse(std::string(first, last), callback, allowExceptions, ignoreComments);
    }
};
extern template class BasicJson<false>;
extern template class BasicJson<true>;
}

namespace std {
template<class It> struct tuple_size<tsukuyomi::json_detail::Item<It>> : integral_constant<size_t, 2> {};
template<size_t I, class It> struct tuple_element<I, tsukuyomi::json_detail::Item<It>> {
    using type = conditional_t<I == 0, const string, typename It::reference>;
};
}
