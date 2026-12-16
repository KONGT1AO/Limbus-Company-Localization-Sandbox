// Standalone host test. Optional UTF-8 input lines: 0/1 (complete/prefix)
// followed by 0/1 (regular/bold), then the source string. One result per line.
#include "../../../../third_party/virtualapp-upstream/lib/src/main/jni/Foundation/LimbusStoryRuby.h"
#include <cassert>
#include <iostream>

int main() {
    using limbus_story_ruby::expand;
    std::string out;
    const std::string line = "<ruby=请>夜</ruby><ruby=多>良</ruby><ruby=指>秀</ruby><ruby=教>苦</ruby>。";
    for (bool bold : {false, true}) {
        assert(expand(line, bold, false, out));
        assert(out.find("<nobr>夜<space=-0.750em><voffset=1em><size=50%>请</size>"
                        "</voffset><space=0.250em></nobr>") == 0);
        assert(out.find("<ruby") == std::string::npos);
        assert(out.find("教</size>") != std::string::npos);
        assert(!expand(out, bold, false, out));
        assert(!expand("普通台词", bold, false, out));
        assert(!expand("<ruby=>甲</ruby>", bold, false, out));
        assert(!expand("<ruby=a><b>甲</b></ruby>", bold, false, out));
        assert(!expand("<ruby=请>夜", bold, false, out));
        assert(expand("前<ruby=请>夜</ru", bold, true, out) && out == "前夜");
        assert(expand("前<ruby=请", bold, true, out) && out == "前");
        assert(expand("前<RUBY=Wayfarer Company>旅者公司</RUBY>后", bold, false, out));
        assert(out.find("Wayfarer Company</size>") != std::string::npos);
        assert(out.find("前<nobr>") == 0 && out.find("</nobr>后") != std::string::npos);
    }
    std::string input;
    while (std::getline(std::cin, input)) {
        assert(input.size() >= 2);
        std::string source = input.substr(2);
        std::cout << (expand(source, input[1] == '1', input[0] == '1', out) ? out : source) << '\n';
    }
}
