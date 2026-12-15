// waste (wst) - runtime values and the error type.
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace wst {

// Every problem the user can cause (syntax or runtime) is a WasteError.
// "line" is the 1-based source line, or 0 if unknown.
struct WasteError : std::runtime_error {
    int line;
    explicit WasteError(const std::string& msg, int ln = 0)
        : std::runtime_error(msg), line(ln) {}
};

enum class VT { Null, Number, String, Bool, List, Dict, Task /* v0.0.4: a handle made by new_task() */ };

// A value is copied when assigned, so changing a copy never changes the original.
// Dictionaries keep insertion order: keys[i] pairs with items[i].
struct Value {
    VT type = VT::Null;
    double num = 0;
    bool b = false;
    std::string str;
    std::vector<Value> items;        // list items OR dictionary values
    std::vector<std::string> keys;   // dictionary keys (parallel to items)

    static Value Num(double d)        { Value v; v.type = VT::Number; v.num = d; return v; }
    static Value Str(std::string s)   { Value v; v.type = VT::String; v.str = std::move(s); return v; }
    static Value Bool(bool x)         { Value v; v.type = VT::Bool; v.b = x; return v; }
    static Value List()               { Value v; v.type = VT::List; return v; }
    static Value Dict()               { Value v; v.type = VT::Dict; return v; }
    static Value TaskRef(int id)      { Value v; v.type = VT::Task; v.num = id; return v; }   // num = 1-based task number

    const char* typeName() const;
    std::string toString() const;   // what "show" prints
    std::string repr() const;       // like toString, but strings get quotes (used inside lists)
    bool equals(const Value& o) const;
    int dictIndex(const std::string& key) const;   // -1 if missing
    void dictSet(const std::string& key, Value v);
};

std::string numberToString(double d);

} // namespace wst
