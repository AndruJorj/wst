// waste (wst) - GUI runtime (text-mode).
//
// Windows are drawn with plain characters in the terminal, and you "click"
// by typing the number shown next to a button or input. All the GUI language
// features (windows, buttons, inputs, properties, event handlers) work the
// same way a graphical backend would use them - only the drawing is simple.
#include <algorithm>
#include <iostream>

#include "interpreter.hpp"

namespace wst {

namespace {

std::vector<std::string> wrapText(const std::string& text, size_t width) {
    std::vector<std::string> lines;
    std::string cur, word;
    auto flushWord = [&]() {
        if (word.empty()) return;
        while (word.size() > width) {           // very long word: hard-split
            if (!cur.empty()) { lines.push_back(cur); cur.clear(); }
            lines.push_back(word.substr(0, width));
            word = word.substr(width);
        }
        if (cur.empty()) cur = word;
        else if (cur.size() + 1 + word.size() <= width) cur += " " + word;
        else { lines.push_back(cur); cur = word; }
        word.clear();
    };
    for (char c : text) {
        if (c == '\n') { flushWord(); lines.push_back(cur); cur.clear(); }
        else if (c == ' ' || c == '\t' || c == '\r') flushWord();
        else word += c;
    }
    flushWord();
    if (!cur.empty() || lines.empty()) lines.push_back(cur);
    return lines;
}

const ExprP* findProp(const std::vector<std::pair<std::string, ExprP>>& props, const char* key) {
    for (const auto& p : props) if (p.first == key) return &p.second;
    return nullptr;
}

std::string trimLine(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

struct Action {
    const ElementDef* el;
};

} // namespace

void Interpreter::openWindow(const std::string& name, int line) {
    if (!windows.count(name))
        throw WasteError("There is no window called \"" + name + "\". Windows are declared with <window " + name + "> ... </window>.", line);
    anyOpened = true;
    if (std::find(openWindows.begin(), openWindows.end(), name) == openWindows.end()) openWindows.push_back(name);
}

void Interpreter::closeWindow(const std::string& name) {
    openWindows.erase(std::remove(openWindows.begin(), openWindows.end(), name), openWindows.end());
}

void Interpreter::runHandler(const StmtP& h) {
    try {
        exec(h);
    } catch (const WasteError& e) {
        std::cerr << "Error on line " << e.line << ": " << e.what() << "\n";
    }
}

void Interpreter::runGui(bool autoOpenFirst) {
    if (windows.empty()) return;
    if (autoOpenFirst && !anyOpened && openWindows.empty()) openWindow(windowOrder.front(), 0);

    while (!openWindows.empty()) {
        std::vector<Action> actions;

        // ---- draw every open window ----
        for (const auto& wname : std::vector<std::string>(openWindows)) {
            const WindowDef& w = *windows[wname];
            size_t width = 50;
            try {
                if (const ExprP* wp = findProp(w.sizeProps, "width")) {
                    Value v = eval(**wp);
                    if (v.type == VT::Number) width = static_cast<size_t>(std::max(30.0, std::min(76.0, v.num / 8.0)));
                }
                std::string title = w.name;
                for (const char* key : {"name", "text"})
                    if (const ExprP* tp = findProp(w.titleProps, key)) { title = eval(**tp).toString(); break; }

                std::string bar(width + 2, '-');
                std::cout << "\n+" << bar << "+\n";
                for (const auto& line : wrapText(title, width)) {
                    size_t left = (width - std::min(width, line.size())) / 2;
                    std::string padded = std::string(left, ' ') + line;
                    padded.resize(width, ' ');
                    std::cout << "| " << padded << " |\n";
                }
                std::cout << "+" << bar << "+\n";

                auto row = [&](const std::string& text) {
                    for (const auto& line : wrapText(text, width)) {
                        std::string padded = line;
                        padded.resize(width, ' ');
                        std::cout << "| " << padded << " |\n";
                    }
                };

                for (const auto& el : w.elements) {
                    std::string label;
                    if (const ExprP* lp = findProp(el.props, "label")) label = eval(**lp).toString();
                    else if (const ExprP* tp = findProp(el.props, "text")) label = eval(**tp).toString();
                    else label = el.name;
                    if (!el.name.empty()) {
                        auto ov = textOverrides.find(el.name);
                        if (ov != textOverrides.end()) label = ov->second;
                    }

                    if (el.tag == "text") {
                        row(label);
                    } else if (el.tag == "button") {
                        actions.push_back({&el});
                        row("[" + std::to_string(actions.size()) + "] " + label);
                    } else if (el.tag == "input") {
                        actions.push_back({&el});
                        std::string value;
                        auto it = inputValues.find(el.name);
                        if (it != inputValues.end()) value = it->second;
                        else if (const ExprP* vp = findProp(el.props, "value")) value = eval(**vp).toString();
                        if (value.empty())
                            if (const ExprP* pp = findProp(el.props, "placeholder")) value = "(" + eval(**pp).toString() + ")";
                        row("[" + std::to_string(actions.size()) + "] " + (label.empty() ? "input" : label) + ": " + value + "_");
                    }
                }
                std::cout << "+" << bar << "+\n";
            } catch (const WasteError& e) {
                std::cerr << "Error on line " << e.line << ": " << e.what() << "\n";
                closeWindow(wname);
            }
        }

        if (openWindows.empty()) break;

        std::cout << (actions.empty() ? "No buttons here. Type q to quit: " : "Type a number to use it, or q to quit: ") << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) break;
        line = trimLine(line);
        if (line.empty()) continue;
        if (line == "q" || line == "quit" || line == "exit") break;

        size_t used = 0;
        int n = 0;
        try { n = std::stoi(line, &used); } catch (...) { used = 0; }
        if (used != line.size() || n < 1 || n > static_cast<int>(actions.size())) {
            std::cout << "Please type one of the numbers shown, or q to quit.\n";
            continue;
        }

        const ElementDef& el = *actions[static_cast<size_t>(n - 1)].el;
        const char* handlerName = el.tag == "button" ? "on_press" : "on_submit";

        if (el.tag == "input") {
            std::cout << "Type text for " << (el.name.empty() ? "input" : el.name) << ": " << std::flush;
            std::string text;
            if (!std::getline(std::cin, text)) break;
            if (!text.empty() && text.back() == '\r') text.pop_back();
            inputValues[el.name] = text;
        }
        for (const auto& h : el.handlers)
            if (h.first == handlerName) runHandler(h.second);
    }
}

} // namespace wst
