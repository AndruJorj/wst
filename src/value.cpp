#include "value.hpp"

#include <cmath>
#include <cstdio>

namespace wst {

std::string numberToString(double d) {
    if (std::isnan(d)) return "not-a-number";
    if (std::isinf(d)) return d < 0 ? "-infinity" : "infinity";
    if (d == 0) return "0";
    char buf[64];
    if (std::floor(d) == d && std::fabs(d) < 1e15) {
        std::snprintf(buf, sizeof buf, "%.0f", d);
    } else {
        std::snprintf(buf, sizeof buf, "%.15g", d);
    }
    return buf;
}

const char* Value::typeName() const {
    switch (type) {
        case VT::Null:   return "nothing";
        case VT::Number: return "number";
        case VT::String: return "string";
        case VT::Bool:   return "boolean";
        case VT::List:   return "list";
        case VT::Dict:   return "dictionary";
        case VT::Task:   return "task";
    }
    return "unknown";
}

std::string Value::repr() const {
    if (type == VT::String) return "\"" + str + "\"";
    return toString();
}

std::string Value::toString() const {
    switch (type) {
        case VT::Null:   return "nothing";
        case VT::Number: return numberToString(num);
        case VT::String: return str;
        case VT::Bool:   return b ? "true" : "false";
        case VT::List: {
            std::string s = "[";
            for (size_t i = 0; i < items.size(); ++i) {
                if (i) s += ", ";
                s += items[i].repr();
            }
            return s + "]";
        }
        case VT::Dict: {
            std::string s = "{";
            for (size_t i = 0; i < items.size(); ++i) {
                if (i) s += ", ";
                s += keys[i] + ": " + items[i].repr();
            }
            return s + "}";
        }
        case VT::Task:   return "<task " + numberToString(num) + ">";
    }
    return "";
}

bool Value::equals(const Value& o) const {
    if (type != o.type) return false;
    switch (type) {
        case VT::Null:   return true;
        case VT::Number: return num == o.num;
        case VT::Task:   return num == o.num;
        case VT::String: return str == o.str;
        case VT::Bool:   return b == o.b;
        case VT::List:
            if (items.size() != o.items.size()) return false;
            for (size_t i = 0; i < items.size(); ++i)
                if (!items[i].equals(o.items[i])) return false;
            return true;
        case VT::Dict:
            if (items.size() != o.items.size()) return false;
            for (size_t i = 0; i < items.size(); ++i) {
                int j = o.dictIndex(keys[i]);
                if (j < 0 || !items[i].equals(o.items[j])) return false;
            }
            return true;
    }
    return false;
}

int Value::dictIndex(const std::string& key) const {
    for (size_t i = 0; i < keys.size(); ++i)
        if (keys[i] == key) return static_cast<int>(i);
    return -1;
}

void Value::dictSet(const std::string& key, Value v) {
    int i = dictIndex(key);
    if (i >= 0) {
        items[i] = std::move(v);
    } else {
        keys.push_back(key);
        items.push_back(std::move(v));
    }
}

} // namespace wst
