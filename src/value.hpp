// waste (wst) - runtime values and the error type.
#pragma once

#include <cstddef>
#include <memory>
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

enum class VT : unsigned char { Null, Number, String, Bool, List, Dict, Task /* v0.0.4: a handle made by new_task() */ };

// The hash table of a bigger dictionary (see Value below). Open addressing over the keys: slots hold positions, -1 = free.
struct DictTable {
    std::vector<int> slots;
    size_t covered = 0;   // how many keys the table covers (a different count means it is out of date)
};

// Owns a DictTable, and is copied by copying the table.
struct TableBox {
    std::unique_ptr<DictTable> p;
    TableBox() = default;
    TableBox(const TableBox& o) : p(o.p ? new DictTable(*o.p) : nullptr) {}
    TableBox& operator=(const TableBox& o) { if (this != &o) p.reset(o.p ? new DictTable(*o.p) : nullptr); return *this; }
    TableBox(TableBox&&) noexcept = default;
    TableBox& operator=(TableBox&&) noexcept = default;
};

// What a text, list or dictionary value points at. Many Values can share one Payload; "rc" counts them.
// A shared Payload is never changed: a Value that wants to change it first makes its own copy (see Value::detach).
struct Payload {
    unsigned rc = 1;
    Payload() = default;
    Payload(const Payload&) = delete;
    Payload& operator=(const Payload&) = delete;
    virtual ~Payload() = default;
    virtual Payload* clone() const = 0;   // an independent copy with rc = 1
};

// A value is copied when assigned, so changing a copy never changes the original. (v0.0.6 stage 3: copying is cheap.
// A Value is only a small header; text, lists and dictionaries live in a shared Payload that is copied only when one of
// the sharing values is changed. The number of values that look at the same list is invisible to the program.)
//
// Reading: str(), items(), keys() give const references and never copy anything.
// Changing: strw() and itemsw() first make the value's payload its own (copying it only if it was shared) and then give
// a reference that may be changed. Dictionaries keep insertion order: keys()[i] pairs with items()[i], and keys are only
// added or removed through dictSet / dictAdd / dictErase, so a dictionary with more than a handful of keys can keep a
// hash table of its keys (built the first time it is needed) and a lookup does not compare against every key.
struct Value {
    VT type = VT::Null;
    bool b = false;
    double num = 0;

    Value() = default;
    Value(const Value& o) : type(o.type), b(o.b), num(o.num), p(o.p) { if (p) ++p->rc; }
    Value(Value&& o) noexcept : type(o.type), b(o.b), num(o.num), p(o.p) { o.p = nullptr; o.type = VT::Null; }
    Value& operator=(const Value& o) {
        // (o may live inside the payload being let go of, so take everything from it first)
        VT t = o.type; bool bb = o.b; double n = o.num; Payload* np = o.p;
        if (np) ++np->rc;
        release();
        type = t; b = bb; num = n; p = np;
        return *this;
    }
    Value& operator=(Value&& o) noexcept {
        if (this == &o) return *this;
        VT t = o.type; bool bb = o.b; double n = o.num; Payload* np = o.p;
        o.p = nullptr; o.type = VT::Null;
        release();
        type = t; b = bb; num = n; p = np;
        return *this;
    }
    ~Value() { release(); }

    static Value Num(double d)        { Value v; v.type = VT::Number; v.num = d; return v; }
    static Value Str(std::string s);
    static Value Bool(bool x)         { Value v; v.type = VT::Bool; v.b = x; return v; }
    static Value List()               { Value v; v.type = VT::List; return v; }
    static Value Dict()               { Value v; v.type = VT::Dict; return v; }
    static Value TaskRef(int id)      { Value v; v.type = VT::Task; v.num = id; return v; }   // num = 1-based task number

    const std::string& str() const;                  // the text ("" if this is not text)
    const std::vector<Value>& items() const;         // list items OR dictionary values (empty for anything else)
    const std::vector<std::string>& keys() const;    // dictionary keys, parallel to items()
    std::string& strw();                             // the text, to be changed
    std::vector<Value>& itemsw();                    // list items / dictionary values, to be changed

    const char* typeName() const;
    std::string toString() const;   // what "show" prints
    std::string repr() const;       // like toString, but strings get quotes (used inside lists)
    bool equals(const Value& o) const;
    bool sameAs(const Value& o) const;   // the very same value (same number, or the same shared text / list / dictionary)
    int dictIndex(const std::string& key) const;   // -1 if missing
    void dictSet(const std::string& key, Value v); // changes the value of a key, or adds the key
    int dictAdd(const std::string& key, Value v);  // adds a key that is not there yet; gives its position
    void dictErase(size_t pos);                    // removes the key (and value) at that position

private:
    Payload* p = nullptr;   // text, list or dictionary contents (null = empty); null for every other kind of value
    void release() { if (p && --p->rc == 0) delete p; p = nullptr; }
    void detach();          // make sure this value is the only one that looks at its payload
    struct DictData* dictw();   // the dictionary's contents, to be changed
    void rebuildTable() const;
    void tableInsert(size_t pos) const;
};

std::string numberToString(double d);

// ---- payloads (below Value because they hold Values)
struct StrData : Payload {
    std::string s;
    explicit StrData(std::string x) : s(std::move(x)) {}
    Payload* clone() const override { return new StrData(s); }
};

struct SeqData : Payload {
    std::vector<Value> v;
    Payload* clone() const override { auto* c = new SeqData(); c->v = v; return c; }
};

struct DictData : SeqData {
    std::vector<std::string> keys;
    mutable TableBox table;
    Payload* clone() const override { auto* c = new DictData(); c->v = v; c->keys = keys; c->table = table; return c; }
};

inline const std::string kEmptyText;
inline const std::vector<Value> kEmptyItems;
inline const std::vector<std::string> kEmptyKeys;

inline Value Value::Str(std::string s) { Value v; v.type = VT::String; v.p = new StrData(std::move(s)); return v; }

inline const std::string& Value::str() const {
    return (type == VT::String && p) ? static_cast<const StrData*>(p)->s : kEmptyText;
}
inline const std::vector<Value>& Value::items() const {
    return ((type == VT::List || type == VT::Dict) && p) ? static_cast<const SeqData*>(p)->v : kEmptyItems;
}
inline const std::vector<std::string>& Value::keys() const {
    return (type == VT::Dict && p) ? static_cast<const DictData*>(p)->keys : kEmptyKeys;
}
inline void Value::detach() {
    Payload* c = p->clone();
    --p->rc;   // (it was shared, so someone else still holds it)
    p = c;
}
inline std::string& Value::strw() {
    if (!p) p = new StrData(std::string());
    else if (p->rc > 1) detach();
    return static_cast<StrData*>(p)->s;
}
inline std::vector<Value>& Value::itemsw() {
    if (!p) p = (type == VT::Dict) ? new DictData() : new SeqData();
    else if (p->rc > 1) detach();
    return static_cast<SeqData*>(p)->v;
}
inline DictData* Value::dictw() {
    if (!p) p = new DictData();
    else if (p->rc > 1) detach();
    return static_cast<DictData*>(p);
}

} // namespace wst
