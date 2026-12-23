//
// Created by luka-piljic on 17/12/2026.
//

#pragma once

// A tiny JSON writer: objects, arrays, unsigned numbers, booleans, null and ASCII strings.
// No JSON library on purpose: this is all the visualizer needs, and it keeps the project's
// dependencies at GoogleTest and Google Benchmark.

#include <bptree/common/assert.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <viz/snapshot.hpp>

namespace bptree::viz {

class JsonWriter {
   public:
    JsonWriter& begin_object() {
        open('{');
        return *this;
    }
    JsonWriter& end_object() {
        close('}');
        return *this;
    }
    JsonWriter& begin_array() {
        open('[');
        return *this;
    }
    JsonWriter& end_array() {
        close(']');
        return *this;
    }

    // An object member's name. The value written next belongs to it.
    JsonWriter& key(std::string_view name) {
        separate();
        write_string(name);
        out_ += ':';
        after_key_ = true;
        return *this;
    }

    JsonWriter& value(std::uint64_t number) {
        separate();
        out_ += std::to_string(number);
        return *this;
    }
    JsonWriter& value(bool flag) {
        separate();
        out_ += flag ? "true" : "false";
        return *this;
    }
    JsonWriter& value(std::string_view text) {
        separate();
        write_string(text);
        return *this;
    }
    JsonWriter& value(const char* text) { return value(std::string_view{text}); }
    JsonWriter& null() {
        separate();
        out_ += "null";
        return *this;
    }
    JsonWriter& value(const std::optional<std::uint64_t>& number) {
        return number ? value(*number) : null();
    }
    JsonWriter& array(const std::vector<std::uint64_t>& numbers) {
        begin_array();
        for (const std::uint64_t n : numbers) {
            value(n);
        }
        return end_array();
    }

    // Splices already written JSON in as one value (a nested document).
    JsonWriter& raw(std::string_view json) {
        separate();
        out_ += json;
        return *this;
    }

    [[nodiscard]] const std::string& str() const {
        BPTREE_ASSERT(first_.empty(), "JSON document has an unclosed object or array");
        return out_;
    }

   private:
    void open(char bracket) {
        separate();
        out_ += bracket;
        first_.push_back(true);
    }
    void close(char bracket) {
        BPTREE_ASSERT(!first_.empty(), "JSON close without an open");
        first_.pop_back();
        out_ += bracket;
    }
    // A comma before every value but the first in its container; none right after a key.
    void separate() {
        if (after_key_) {
            after_key_ = false;
            return;
        }
        if (!first_.empty()) {
            if (!first_.back()) {
                out_ += ',';
            }
            first_.back() = false;
        }
    }
    // ASCII only: quotes, backslashes and control characters are escaped.
    void write_string(std::string_view text) {
        out_ += '"';
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out_ += '\\';
                out_ += c;
            } else if (static_cast<unsigned char>(c) < 0x20) {
                constexpr std::string_view kHex = "0123456789abcdef";
                out_ += "\\u00";
                out_ += kHex[static_cast<unsigned char>(c) >> 4U];
                out_ += kHex[static_cast<unsigned char>(c) & 0xFU];
            } else {
                out_ += c;
            }
        }
        out_ += '"';
    }

    std::string out_;
    std::vector<bool> first_;  // one entry per open container: nothing written into it yet
    bool after_key_ = false;
};

inline void write_json(JsonWriter& w, const PageView& page) {
    w.begin_object();
    w.key("id").value(page.id);
    w.key("level").value(std::uint64_t{page.level});
    w.key("keys").array(page.keys);
    if (page.level > 0) {
        w.key("children").array(page.children);
    } else {
        w.key("next").value(page.next);
        w.key("prev").value(page.prev);
    }
    w.end_object();
}

inline void write_json(JsonWriter& w, const Snapshot& snap) {
    w.begin_object();
    w.key("root").value(snap.root);
    w.key("height").value(std::uint64_t{snap.height});
    w.key("size").value(snap.size);
    w.key("leaf_capacity").value(std::uint64_t{snap.leaf_capacity});
    w.key("inner_capacity").value(std::uint64_t{snap.inner_capacity});
    w.key("pages").begin_array();
    for (const PageView& page : snap.pages) {
        write_json(w, page);
    }
    w.end_array();
    w.end_object();
}

[[nodiscard]] inline std::string to_json(const Snapshot& snap) {
    JsonWriter w;
    write_json(w, snap);
    return w.str();
}

}  // namespace bptree::viz
