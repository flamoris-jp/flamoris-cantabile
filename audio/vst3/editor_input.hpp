// SPDX-License-Identifier: Apache-2.0
// Closed, platform-independent GUI input contract. No OS handles or desktop input.
#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <set>
#include <map>
#include <stdexcept>
namespace cantabile::editor {
using json = nlohmann::json;
inline void require(bool ok) { if (!ok) throw std::invalid_argument("invalid_editor_input"); }
inline void object(const json& j, std::initializer_list<const char*> fields) {
    require(j.is_object());
    for (const auto& [key, value] : j.items()) {
        bool found = false; for (auto f : fields) if (key == f) found = true;
        require(found && !value.is_null());
    }
}
inline int integer(const json& j, const char* key, int lo, int hi) {
    require(j.contains(key) && j[key].is_number_integer());
    auto v = j[key].get<std::int64_t>(); require(v >= lo && v <= hi); return static_cast<int>(v);
}
inline int key_code(const std::string& name) {
    if (name.size() == 1 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9'))) return name[0];
    if (name.size() >= 2 && name[0] == 'F') {
        for (int n=1; n<=24; ++n) if (name == "F" + std::to_string(n)) return 0x6f + n;
    }
    static const std::map<std::string,int> keys{{"Backspace",8},{"Tab",9},{"Enter",13},{"Shift",16},{"Control",17},{"Alt",18},
        {"Escape",27},{"Space",32},{"PageUp",33},{"PageDown",34},{"End",35},{"Home",36},{"Left",37},{"Up",38},{"Right",39},{"Down",40},
        {"Insert",45},{"Delete",46},{"Num0",96},{"Num1",97},{"Num2",98},{"Num3",99},{"Num4",100},{"Num5",101},{"Num6",102},
        {"Num7",103},{"Num8",104},{"Num9",105},{"Multiply",106},{"Add",107},{"Subtract",109},{"Decimal",110},{"Divide",111},
        {"Semicolon",186},{"Equal",187},{"Comma",188},{"Minus",189},{"Period",190},{"Slash",191},{"Backquote",192},
        {"BracketLeft",219},{"Backslash",220},{"BracketRight",221},{"Quote",222}};
    auto it = keys.find(name); require(it != keys.end()); return it->second;
}
inline void point(const json& j) { integer(j,"x",0,8191); integer(j,"y",0,8191); }
inline void validate(const json& actions) {
    require(actions.is_array() && !actions.empty() && actions.size() <= 128);
    std::set<int> held;
    for (const auto& a : actions) {
        require(a.is_object() && a.contains("op") && a["op"].is_string());
        const auto op = a["op"].get<std::string>();
        if (op == "request_window_share") {
            object(a,{"op","snapshot_id","candidate_id"});require(actions.size()==1);
            for(auto field:{"snapshot_id","candidate_id"})require(a.contains(field)&&a[field].is_string()&&!a[field].get<std::string>().empty()&&a[field].get<std::string>().size()<=32);
        } else if (op == "text") {
            object(a,{"op","text"}); require(a.contains("text") && a["text"].is_string());
            auto s=a["text"].get<std::string>(); require(!s.empty() && s.size()<=4096 && s.find('\0')==std::string::npos);
            for (unsigned char c:s) require(c>=32 || c=='\n' || c=='\r' || c=='\t');
        } else if (op == "key_press" || op == "key_down" || op == "key_up") {
            object(a,{"op","key","modifiers"}); require(a.contains("key") && a["key"].is_string());
            int key=key_code(a["key"].get<std::string>()); std::set<int> mods=held;
            if (a.contains("modifiers")) {
                require(op=="key_press" && a["modifiers"].is_array() && a["modifiers"].size()<=3);
                std::set<int> unique;
                for (const auto& m:a["modifiers"]) { require(m.is_string()); int k=key_code(m.get<std::string>());
                    require((k==16 || k==17 || k==18) && unique.insert(k).second); mods.insert(k); }
            }
            // No shell/task switching/system-attention combinations, including held modifiers.
            require(!(mods.contains(18) && (key==9 || key==27 || key==32)));
            require(!(mods.contains(17) && key==27));
            require(!(mods.contains(17) && mods.contains(18) && key==46));
            if(op=="key_down") held.insert(key);
            if(op=="key_up") held.erase(key);
        } else if (op == "drag") {
            object(a,{"op","button","path"}); require(a.contains("button") && a["button"].is_string());
            require(a["button"]=="left" || a["button"]=="right" || a["button"]=="middle");
            require(a.contains("path") && a["path"].is_array() && a["path"].size()>=2 && a["path"].size()<=128);
            for(const auto& p:a["path"]) { object(p,{"x","y"}); point(p); }
        } else if (op=="mouse_move" || op=="mouse_down" || op=="mouse_up" || op=="click" || op=="double_click" || op=="wheel") {
            if(op=="wheel") { object(a,{"op","x","y","delta","horizontal"}); integer(a,"delta",-1200,1200);
                if(a.contains("horizontal")) require(a["horizontal"].is_boolean()); }
            else if(op=="mouse_move") object(a,{"op","x","y"});
            else { object(a,{"op","x","y","button"}); require(a.contains("button") && a["button"].is_string());
                require(a["button"]=="left" || a["button"]=="right" || a["button"]=="middle"); }
            point(a);
        } else if(op=="release_all") object(a,{"op"});
        else require(false);
    }
    // Keep modifier state scoped to one batch; an isolated key-down may not leak to later calls.
    require(!held.contains(16) && !held.contains(17) && !held.contains(18));
}
}
