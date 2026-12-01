// SPDX-License-Identifier: Apache-2.0
#include "../audio/vst3/editor_input.hpp"
#include <iostream>
using cantabile::editor::json;
int main(){
    int checked=0;
    auto check=[&](const char* source,bool expected){bool valid=true;try{cantabile::editor::validate(json::parse(source));}catch(...){valid=false;}
        if(valid!=expected){std::cerr<<"Input policy regression: "<<source<<'\n';std::exit(1);}++checked;};
    check(R"([{"op":"key_press","key":"F11"}])",true);
    check(R"([{"op":"key_press","key":"A","modifiers":["Control"]}])",true);
    check(R"([{"op":"key_down","key":"Shift"},{"op":"key_press","key":"Left"},{"op":"key_up","key":"Shift"}])",true);
    check(R"([{"op":"text","text":"愛乃🦑"}])",true);
    check(R"([{"op":"drag","button":"left","path":[{"x":0,"y":0},{"x":8191,"y":8191}]}])",true);
    check(R"([{"op":"wheel","x":10,"y":20,"delta":-120,"horizontal":true}])",true);
    check(R"([{"op":"double_click","x":10,"y":20,"button":"right"}])",true);
    check(R"([{"op":"mouse_down","x":1,"y":1,"button":"middle"},{"op":"mouse_up","x":1,"y":1,"button":"middle"}])",true);
    check(R"([{"op":"release_all"}])",true);
    check(R"([{"op":"request_window_share","snapshot_id":"3","candidate_id":"d2"}])",false);
    check(R"([{"op":"request_window_share","snapshot_id":"3","candidate_id":"d2","hwnd":123}])",false);
    check(R"([{"op":"request_window_share","snapshot_id":"3","candidate_id":"d2"},{"op":"key_press","key":"Enter"}])",false);
    check(R"([])",false);check(R"([{"op":"exec","text":"anything"}])",false);
    check(R"([{"op":"text","text":"x","hwnd":42}])",false);
    check(R"([{"op":"key_press","key":"Win"}])",false);
    check(R"([{"op":"key_press","key":"Tab","modifiers":["Alt"]}])",false);
    check(R"([{"op":"key_down","key":"Alt"},{"op":"key_press","key":"Tab"},{"op":"key_up","key":"Alt"}])",false);
    check(R"([{"op":"key_press","key":"Escape","modifiers":["Control","Shift"]}])",false);
    check(R"([{"op":"key_press","key":"Delete","modifiers":["Control","Alt"]}])",false);
    check(R"([{"op":"key_down","key":"Control"}])",false);
    check(R"([{"op":"click","x":-1,"y":0,"button":"left"}])",false);
    check(R"([{"op":"click","x":0.5,"y":0,"button":"left"}])",false);
    check(R"([{"op":"click","x":8192,"y":0,"button":"left"}])",false);
    check(R"([{"op":"click","x":0,"y":0,"button":"back"}])",false);
    check(R"([{"op":"wheel","x":0,"y":0,"delta":1201}])",false);
    check(R"([{"op":"drag","button":"left","path":[{"x":0,"y":0}]}])",false);
    check(R"([{"op":"key_press","key":"F25"}])",false);
    std::cout<<checked<<" editor input policy cases passed\n";
}
