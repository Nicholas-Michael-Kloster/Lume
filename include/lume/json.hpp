#pragma once

#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace lume {

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    JsonValue() : data_(nullptr) {}
    JsonValue(std::nullptr_t) : data_(nullptr) {}
    JsonValue(bool b) : data_(b) {}
    JsonValue(int v) : data_(static_cast<double>(v)) {}
    JsonValue(int64_t v) : data_(static_cast<double>(v)) {}
    JsonValue(double d) {
        if (!std::isfinite(d)) {
            throw std::invalid_argument("Non-finite float not permitted in JSON");
        }
        data_ = d;
    }
    JsonValue(const char* s) : data_(std::string(s ? s : "")) {}
    JsonValue(std::string s) : data_(std::move(s)) {}
    JsonValue(std::string_view sv) : data_(std::string(sv)) {}
    JsonValue(Array a) : data_(std::move(a)) {}
    JsonValue(Object o) : data_(std::move(o)) {}

    [[nodiscard]] bool is_null() const noexcept { return std::holds_alternative<std::nullptr_t>(data_); }
    [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data_); }
    [[nodiscard]] bool is_number() const noexcept { return std::holds_alternative<double>(data_); }
    [[nodiscard]] bool is_string() const noexcept { return std::holds_alternative<std::string>(data_); }
    [[nodiscard]] bool is_array() const noexcept { return std::holds_alternative<Array>(data_); }
    [[nodiscard]] bool is_object() const noexcept { return std::holds_alternative<Object>(data_); }

    [[nodiscard]] bool as_bool(bool fallback = false) const noexcept {
        if (const auto* p = std::get_if<bool>(&data_)) return *p;
        return fallback;
    }

    [[nodiscard]] double as_double(double fallback = 0.0) const noexcept {
        if (const auto* p = std::get_if<double>(&data_)) {
            return std::isfinite(*p) ? *p : fallback;
        }
        return fallback;
    }

    [[nodiscard]] int as_int(int fallback = 0) const noexcept {
        if (const auto* p = std::get_if<double>(&data_)) {
            if (std::isfinite(*p)) return static_cast<int>(std::llround(*p));
        }
        return fallback;
    }

    [[nodiscard]] std::string as_string(std::string_view fallback = "") const {
        if (const auto* p = std::get_if<std::string>(&data_)) return *p;
        return std::string(fallback);
    }

    [[nodiscard]] const Array& as_array() const {
        static const Array kEmpty;
        if (const auto* p = std::get_if<Array>(&data_)) return *p;
        return kEmpty;
    }

    [[nodiscard]] Array& as_array_mut() {
        if (!is_array()) data_ = Array{};
        return std::get<Array>(data_);
    }

    [[nodiscard]] const Object& as_object() const {
        static const Object kEmpty;
        if (const auto* p = std::get_if<Object>(&data_)) return *p;
        return kEmpty;
    }

    [[nodiscard]] Object& as_object_mut() {
        if (!is_object()) data_ = Object{};
        return std::get<Object>(data_);
    }

    [[nodiscard]] bool contains(const std::string& key) const noexcept {
        const auto* obj = std::get_if<Object>(&data_);
        return obj && obj->find(key) != obj->end();
    }

    [[nodiscard]] const JsonValue& get(const std::string& key) const noexcept {
        static const JsonValue kNull;
        const auto* obj = std::get_if<Object>(&data_);
        if (!obj) return kNull;
        auto it = obj->find(key);
        return it != obj->end() ? it->second : kNull;
    }

    JsonValue& operator[](const std::string& key) {
        return as_object_mut()[key];
    }

    static JsonValue parse(std::string_view input);
    [[nodiscard]] std::string dump(int indent = 2) const;

private:
    Storage data_;
};

JsonValue deep_merge_json(const JsonValue& base, const JsonValue& override_val);

}  // namespace lume
