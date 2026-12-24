#pragma once
#include <string>
#include <vector>

// GRID's way from screen to screen is data: system\flow.bin, a binary XML file that it reads as it starts.
// Each node is a step, with the state that does its work (one of the node's own name unless it says
// another), and its links say which step may come next. Here a node gets another state and a link another
// target, always by a name the file has already: nothing in it moves, and it keeps its size.
namespace grid1vr {

class MenuFlow {
public:
    explicit MenuFlow(std::string& file) noexcept; // changed in place
    bool Valid() const noexcept { return !texts.empty() && elements && attributes; }
    // False, and a line in the log, when the file has no such node, link or name.
    bool SetState(const char* node, const char* state) noexcept;
    bool SetLink(const char* node, const char* link, const char* target) noexcept;

private:
    struct Element { unsigned name, value, attributes, firstAttribute, children, firstChild; };
    struct Attribute { unsigned name, value; };
    bool Is(unsigned text, const char* name) const noexcept { return text < texts.size() && texts[text] == name; }
    Attribute* Find(const Element& element, const char* attribute) noexcept;
    Element* Node(const char* id) noexcept;
    bool Set(Attribute* attribute, const char* text) noexcept;

    std::vector<std::string> texts;
    Element* elements{};
    Attribute* attributes{};
    unsigned elementCount = 0, attributeCount = 0;
};

} // namespace grid1vr
