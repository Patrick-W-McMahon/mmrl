/*
 * A small JSON-like value tree, used for result metadata and for writing
 * yt-dlp-compatible JSON. Objects keep their keys in insertion order.
 */
#ifndef MMRL_VALUE_HPP
#define MMRL_VALUE_HPP

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mmrl {

class Value {
public:
    enum class Type { Null, Bool, Int, Double, String, Array, Object };
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    Value() = default;
    static Value boolean(bool b) {
        Value v;
        v.type_ = Type::Bool;
        v.bool_ = b;
        return v;
    }
    static Value integer(std::int64_t i) {
        Value v;
        v.type_ = Type::Int;
        v.int_ = i;
        return v;
    }
    static Value number(double d) {
        Value v;
        v.type_ = Type::Double;
        v.double_ = d;
        return v;
    }
    static Value string(std::string s) {
        Value v;
        v.type_ = Type::String;
        v.string_ = std::move(s);
        return v;
    }
    static Value array() {
        Value v;
        v.type_ = Type::Array;
        return v;
    }
    static Value object() {
        Value v;
        v.type_ = Type::Object;
        return v;
    }

    Type type() const noexcept { return type_; }
    bool is_null() const noexcept { return type_ == Type::Null; }
    bool is_string() const noexcept { return type_ == Type::String; }
    bool is_number() const noexcept { return type_ == Type::Int || type_ == Type::Double; }
    bool is_object() const noexcept { return type_ == Type::Object; }
    bool is_bool() const noexcept { return type_ == Type::Bool; }
    bool is_int() const noexcept { return type_ == Type::Int; }
    bool is_double() const noexcept { return type_ == Type::Double; }
    bool is_array() const noexcept { return type_ == Type::Array; }

    bool as_bool() const noexcept { return bool_; }
    std::int64_t as_int() const noexcept { return type_ == Type::Int ? int_ : static_cast<std::int64_t>(double_); }
    double as_double() const noexcept { return type_ == Type::Int ? static_cast<double>(int_) : double_; }
    const std::string &as_string() const noexcept { return string_; }
    Array &items() noexcept { return array_; }
    const Array &items() const noexcept { return array_; }
    Object &members() noexcept { return object_; }
    const Object &members() const noexcept { return object_; }

    /* Object access. find returns nullptr when the key is absent. */
    const Value *find(const std::string &key) const {
        for (const auto &m : object_) {
            if (m.first == key) return &m.second;
        }
        return nullptr;
    }
    Value *find(const std::string &key) {
        for (auto &m : object_) {
            if (m.first == key) return &m.second;
        }
        return nullptr;
    }
    /* Sets key, replacing an existing value in place or appending. */
    void set(const std::string &key, Value value) {
        if (Value *existing = find(key)) {
            *existing = std::move(value);
        } else {
            object_.emplace_back(key, std::move(value));
        }
    }
    void erase(const std::string &key) {
        for (auto it = object_.begin(); it != object_.end(); ++it) {
            if (it->first == key) {
                object_.erase(it);
                return;
            }
        }
    }
    void push(Value value) { array_.push_back(std::move(value)); }

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    std::int64_t int_ = 0;
    double double_ = 0.0;
    std::string string_;
    Array array_;
    Object object_;
};

/* Writes v as compact JSON. Strings must already be valid UTF-8. */
void write_json(const Value &v, std::string &out);

/* Reads strict JSON into out. Returns false, leaving out alone, on bad input. */
bool read_json(std::string_view text, Value &out);

/* A double as Python's repr writes it: "30.0", "1e-05", "inf", "nan". */
std::string python_float(double d);

}  // namespace mmrl

#endif
