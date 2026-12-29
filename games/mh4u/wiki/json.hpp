#pragma once

// A small JSON writer: objects and arrays, commas handled.

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>

namespace mhf::mh4u::wiki {

class Json {
public:
    Json &begin_object(std::string_view key = {}) { return open(key, '{'); }
    Json &begin_array(std::string_view key = {}) { return open(key, '['); }
    Json &end_object() { return close('}'); }
    Json &end_array() { return close(']'); }
    Json &value(std::string_view key, std::string_view text) {
        prefix(key);
        quote(text);
        return *this;
    }
    Json &value(std::string_view key, const char *text) { return value(key, std::string_view(text)); }
    Json &value(std::string_view key, long long number) { return raw(key, std::to_string(number)); }
    Json &value(std::string_view key, int number) { return value(key, static_cast<long long>(number)); }
    Json &value(std::string_view key, unsigned number) { return value(key, static_cast<long long>(number)); }
    Json &value(std::string_view key, double number) {
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.4g", number);
        return raw(key, buffer);
    }
    Json &value(std::string_view key, bool flag) { return raw(key, flag ? "true" : "false"); }
    Json &null(std::string_view key = {}) { return raw(key, "null"); }
    // An array's elements: the same without a key.
    template <class T> Json &item(T v) { return value(std::string_view{}, v); }
    // A text per language: {"en": "...", "fr": "..."}.
    Json &text(std::string_view key, const std::map<std::string, std::string> &by_language) {
        begin_object(key);
        for (const auto &[language, string] : by_language) value(language, std::string_view(string));
        return end_object();
    }
    [[nodiscard]] const std::string &str() const { return out_; }

private:
    Json &raw(std::string_view key, std::string_view text) {
        prefix(key);
        out_ += text;
        return *this;
    }
    Json &open(std::string_view key, char c) {
        prefix(key);
        out_ += c;
        first_ = true;
        return *this;
    }
    Json &close(char c) {
        out_ += c;
        first_ = false;
        return *this;
    }
    void prefix(std::string_view key) {
        if (!first_) out_ += ',';
        first_ = false;
        if (!key.empty()) {
            quote(key);
            out_ += ':';
        }
    }
    void quote(std::string_view text) {
        out_ += '"';
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out_ += '\\';
                out_ += c;
            } else if (c == '\n') {
                out_ += "\\n";
            } else if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out_ += buffer;
            } else {
                out_ += c;
            }
        }
        out_ += '"';
    }
    std::string out_;
    bool first_ = true;
};

} // namespace mhf::mh4u::wiki
