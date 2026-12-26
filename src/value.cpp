#include "value.hpp"

#include <cmath>
#include <functional>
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
    if (type == VT::String) return "\"" + str() + "\"";
    return toString();
}

std::string Value::toString() const {
    switch (type) {
        case VT::Null:   return "nothing";
        case VT::Number: return numberToString(num);
        case VT::String: return str();
        case VT::Bool:   return b ? "true" : "false";
        case VT::List: {
            const auto& it = items();
            std::string s = "[";
            for (size_t i = 0; i < it.size(); ++i) {
                if (i) s += ", ";
                s += it[i].repr();
            }
            return s + "]";
        }
        case VT::Dict: {
            const auto& it = items();
            const auto& ks = keys();
            std::string s = "{";
            for (size_t i = 0; i < it.size(); ++i) {
                if (i) s += ", ";
                s += ks[i] + ": " + it[i].repr();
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
        case VT::String: return str() == o.str();
        case VT::Bool:   return b == o.b;
        case VT::List: {
            const auto& x = items();
            const auto& y = o.items();
            if (x.size() != y.size()) return false;
            for (size_t i = 0; i < x.size(); ++i)
                if (!x[i].equals(y[i])) return false;
            return true;
        }
        case VT::Dict: {
            const auto& x = items();
            const auto& y = o.items();
            const auto& ks = keys();
            if (x.size() != y.size()) return false;
            for (size_t i = 0; i < x.size(); ++i) {
                int j = o.dictIndex(ks[i]);
                if (j < 0 || !x[i].equals(y[static_cast<size_t>(j)])) return false;
            }
            return true;
        }
    }
    return false;
}

bool Value::sameAs(const Value& o) const {
    if (type != o.type) return false;
    switch (type) {
        case VT::Null:   return true;
        case VT::Number: return num == o.num;
        case VT::Task:   return num == o.num;
        case VT::Bool:   return b == o.b;
        default:         return p == o.p;   // text, list or dictionary: the very same payload (null = both empty)
    }
}

// Dictionaries with this many keys or fewer are searched one key after another (no table needed).
static const size_t SMALL_DICT = 8;

void Value::tableInsert(size_t pos) const {
    const DictData* d = static_cast<const DictData*>(p);
    std::vector<int>& slots = d->table.p->slots;
    size_t mask = slots.size() - 1;
    size_t h = std::hash<std::string>{}(d->keys[pos]) & mask;
    while (slots[h] >= 0) h = (h + 1) & mask;
    slots[h] = static_cast<int>(pos);
}

void Value::rebuildTable() const {
    const DictData* d = static_cast<const DictData*>(p);
    size_t cap = 16;
    while (cap < d->keys.size() * 2) cap <<= 1;   // never more than half full
    if (!d->table.p) d->table.p.reset(new DictTable());
    d->table.p->slots.assign(cap, -1);
    for (size_t i = 0; i < d->keys.size(); ++i) tableInsert(i);
    d->table.p->covered = d->keys.size();
}

int Value::dictIndex(const std::string& key) const {
    if (type != VT::Dict || !p) return -1;
    const DictData* d = static_cast<const DictData*>(p);
    if (d->keys.size() <= SMALL_DICT) {
        for (size_t i = 0; i < d->keys.size(); ++i)
            if (d->keys[i] == key) return static_cast<int>(i);
        return -1;
    }
    if (!d->table.p || d->table.p->covered != d->keys.size()) rebuildTable();
    const std::vector<int>& slots = d->table.p->slots;
    size_t mask = slots.size() - 1;
    size_t h = std::hash<std::string>{}(key) & mask;
    while (slots[h] >= 0) {
        if (d->keys[static_cast<size_t>(slots[h])] == key) return slots[h];
        h = (h + 1) & mask;
    }
    return -1;
}

int Value::dictAdd(const std::string& key, Value v) {
    DictData* d = dictw();
    d->keys.push_back(key);
    d->v.push_back(std::move(v));
    size_t pos = d->keys.size() - 1;
    // keep an up-to-date table up to date; otherwise it is rebuilt (larger) the next time it is needed
    if (d->table.p && d->table.p->covered == pos && d->keys.size() * 2 <= d->table.p->slots.size()) {
        tableInsert(pos);
        d->table.p->covered = d->keys.size();
    }
    return static_cast<int>(pos);
}

void Value::dictErase(size_t pos) {
    DictData* d = dictw();
    d->keys.erase(d->keys.begin() + static_cast<std::ptrdiff_t>(pos));
    d->v.erase(d->v.begin() + static_cast<std::ptrdiff_t>(pos));
    d->table.p.reset();   // positions have moved: a new table is built when it is next needed
}

void Value::dictSet(const std::string& key, Value v) {
    int i = dictIndex(key);
    if (i >= 0) dictw()->v[static_cast<size_t>(i)] = std::move(v);
    else dictAdd(key, std::move(v));
}

} // namespace wst
