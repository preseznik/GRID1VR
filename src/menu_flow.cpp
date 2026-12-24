#include "menu_flow.h"
#include "common.h"
#include <cstring>

namespace grid1vr {
namespace {

// The file is made of chunks: a kind, "\"Rr", a size and its data, which may be more chunks.
constexpr char kElements = 0x1B, kAttributes = 0x1C, kTexts = 0x1D, kPlaces = 0x1E;

struct Parts {
    char* at[0x20]{};
    unsigned size[0x20]{};
};

bool IsChunk(const char* at, const char* end) { return end - at >= 8 && memcmp(at + 1, "\"Rr", 3) == 0; }

void Walk(char* at, char* end, Parts& parts) {
    while(end - at >= 8) {
        if(!IsChunk(at, end)) {
            ++at; // some are followed by blanks
            continue;
        }
        unsigned size;
        memcpy(&size, at + 4, 4);
        char* const data = at + 8;
        if(size > unsigned(end - data)) return;
        if(IsChunk(data, data + size)) Walk(data, data + size, parts);
        else if(const unsigned char kind = *at; kind < 0x20 && !parts.at[kind]) {
            parts.at[kind] = data;
            parts.size[kind] = size;
        }
        at = data + size;
    }
}

} // namespace

MenuFlow::MenuFlow(std::string& file) noexcept {
    Parts parts;
    if(!IsChunk(file.data(), file.data() + file.size())) return;
    Walk(file.data() + 8, file.data() + file.size(), parts);
    if(!parts.at[kElements] || !parts.at[kAttributes] || !parts.at[kTexts] || !parts.at[kPlaces]) return;
    elements = reinterpret_cast<Element*>(parts.at[kElements]);
    elementCount = parts.size[kElements] / sizeof(Element);
    attributes = reinterpret_cast<Attribute*>(parts.at[kAttributes]);
    attributeCount = parts.size[kAttributes] / sizeof(Attribute);
    const unsigned count = parts.size[kPlaces] / 4, size = parts.size[kTexts];
    texts.reserve(count);
    for(unsigned i = 0; i < count; ++i) {
        unsigned place;
        memcpy(&place, parts.at[kPlaces] + i * 4, 4);
        texts.emplace_back(place < size ? std::string(parts.at[kTexts] + place, strnlen(parts.at[kTexts] + place, size - place)) : std::string());
    }
}

MenuFlow::Attribute* MenuFlow::Find(const Element& element, const char* attribute) noexcept {
    for(unsigned i = element.firstAttribute; i < element.firstAttribute + element.attributes && i < attributeCount; ++i)
        if(Is(attributes[i].name, attribute)) return &attributes[i];
    return nullptr;
}

MenuFlow::Element* MenuFlow::Node(const char* id) noexcept {
    for(unsigned i = 0; i < elementCount; ++i) {
        if(!Is(elements[i].name, "node")) continue;
        const Attribute* const own = Find(elements[i], "id");
        if(own && Is(own->value, id)) return &elements[i];
    }
    Log("menus: GRID has no step \"%s\"", id);
    return nullptr;
}

bool MenuFlow::Set(Attribute* attribute, const char* text) noexcept {
    for(unsigned i = 0; attribute && i < texts.size(); ++i) {
        if(texts[i] != text) continue;
        attribute->value = i;
        return true;
    }
    return false;
}

bool MenuFlow::SetState(const char* node, const char* state) noexcept {
    const Element* const element = Node(node);
    if(!element) return false;
    if(Set(Find(*element, "state"), state)) return true;
    Log("menus: the step \"%s\" cannot get the state \"%s\"", node, state);
    return false;
}

bool MenuFlow::SetLink(const char* node, const char* link, const char* target) noexcept {
    const Element* const element = Node(node);
    if(!element) return false;
    for(unsigned i = element->firstChild; i < element->firstChild + element->children && i < elementCount; ++i) {
        if(!Is(elements[i].name, "link")) continue;
        const Attribute* const own = Find(elements[i], "id");
        if(own && Is(own->value, link) && Node(target) && Set(Find(elements[i], "node"), target)) return true;
    }
    Log("menus: the step \"%s\" has no link \"%s\" for \"%s\"", node, link, target);
    return false;
}

} // namespace grid1vr
