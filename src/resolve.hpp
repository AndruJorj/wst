// waste (wst) - program preparation: one walk over the syntax tree before it runs.
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "ast.hpp"

namespace wst {

// Every variable name in a program (and in the files it loads) gets a small number, so the interpreter can find a
// variable by number instead of hashing its name each time. Numbers are never reused or forgotten.
struct NameTable {
    std::unordered_map<std::string, int> ids;
    std::vector<std::string> names;
    int id(const std::string& name) {
        auto it = ids.find(name);
        if (it != ids.end()) return it->second;
        int n = static_cast<int>(names.size());
        ids.emplace(name, n);
        names.push_back(name);
        return n;
    }
};

// Fills in the notes the interpreter uses to run faster (operator codes, hot library calls, which
// expressions cannot change variables). It never changes what a program means, and everything still
// runs correctly on a node that was not prepared. Safe to call more than once on the same statements.
// It also numbers the variables (NameTable above) and the parameters of functions.
void prepare(const std::vector<StmtP>& program, NameTable& names);

} // namespace wst
