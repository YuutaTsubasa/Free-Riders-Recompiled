// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Widescreen UI (W3): one rule per UI element, looked up by the element's identity, and the layout math the renderer
// applies to a draw's viewport and scissor. No vertex is read or rewritten.
//
// Identity. Free Riders does not use Sonic Team's CSD scene trees: its 2D layer is the in-house nspOO framework
// (RTTI clsOOFlashMgr, clsOOFMSprite, clsOOFMShapeSymbol, clsOOFMSequence, clsXbox360Draw2d) loading unnamed
// packed archives, so there is no scene/cast path to hash. Every element is drawn by its own title function through
// a shared drawer layer (sprite drawer 824C06E0 returning to 824C08A4, its callers, the recursive node drawer, the
// tree root and the textured-quad path). The most stable identity the title offers is therefore the first guest
// return address above that shared layer: the call site inside the element's own function (semantics as upstream's
// race_hud_owners.h, which found these sites by tracing; re-derived and extended here with CORE_WIDE_PROBE=2).
#include "aspect.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::live::ui {

// Rule flags (one set per player count).
enum Flag : uint32_t {
    center=1u,    // keep in the centred 16:9 area (also the default for an unlisted element drawn by the shared layer)
    left=2u,      // edge mode: anchor the element's 16:9 area at the left window edge
    right=4u,     // edge mode: anchor at the right window edge
    half=8u,      // left or right by the half of the 1280 layout the sprite is in (centred when it cannot be read)
    stretch=16u,  // cover the whole width (full-screen fades, flashes, composites)
    skip=32u,     // leave the draw exactly as the title issued it
    backdrop=64u, // menu backdrop: in a 16:9 screen, drawn across the whole wide frame
    projected=128u, // B3: projected through the current 3D camera: whole frame with a wide camera, else centred
    solo=512u,    // B3: a menu frame drawing this element shows only its 16:9 screen, with black bars (movies)
    follow=256u,  // B3: a 16:9-sized sprite placed from a 3D position (COM tags): keeps its size, its centre goes where
                  // the whole-width projection puts it. Needs the sprite's centre (centred when it cannot be read)
};
struct Rule { uint32_t site=0, one_player=0, two_players=0; };

// Text table: one rule per line, "<site> <one-player flags> [<two-player flags>]  # note". Flags are joined by '|'.
// A missing two-player column repeats the one-player flags.
inline constexpr std::string_view default_rules = R"(
# Race HUD (one player). Left column: rings and level, skills, frame, rank, lap and record.
0x82401C9C left            # rings
0x82401CE0 left            # LV
0x824023BC left            # skill icons
0x82402404 left            # skill icons
0x82402088 left            # left column frame and effects
0x82402300 left            # rank
0x82400624 left            # rank effects
0x8240069C left            # LAP, RECORD
# Right column: map with its markers, speed gauge.
0x823EFF80 right           # map
0x82403158 right           # map markers
0x823F97E4 right  half     # speed gauge
0x823F9AF4 right  half     # SPEED
0x823F9D8C half            # speed digits, gauge bar and effects at both edges (upstream race_hud_owners.h, ad12749)
0x823FC63C center half     # item gauge scale (bottom centre)
0x823FC474 follow half     # rivals' COM tags (B3 test run tag5: W3 had taken this for the item gauge's icons)
0x8240A5D4 center          # TIME panel
0x8240A670 center          # TIME digits
# On Your Gear (the calibration before a race, title 1280 view of the race buffer): the board-spin icon, a model drawn
# by the screen itself (82238560 through the model draw); without a rule it was spread over the whole wide frame.
0x82238560 center          # On Your Gear board-spin icon
# Story screen (sub_823DBD..: buffer 1762, whole view; B3 probe, W3 had taken them for COM tags): its TV frame and
# subtitle are 16:9 layout.
0x823E3290 center          # story subtitle text
0x823E7270 center          # story screen frame
0x823F0100 center          # story screen frame
0x82240F74 center half     # two-player time
0x823F09C8 center half     # item gauge icons (B3 test run tag4)
# World Grand Prix mission counters (panel pieces and digits, by the half they sit in).
0x823FE9E8 half
0x823FEA48 half
0x823FEAA8 half
0x823FEB48 half
0x823FEBB8 half
0x823FEAC8 half
0x823FEAE0 half
0x823FEBD8 half
0x823FEBF0 half
0x823FEC28 half
# Race full-screen overlays drawn through the textured-quad path (survey: race overlays sub_82447CD0 and the
# composite after it); they keep covering the whole frame.
0x82447DFC stretch
0x824483DC stretch
# Menus: the title screen's backdrop (sky scene) is drawn across the whole wide frame.
0x828097D8 backdrop        # scene draw call site (sky, calibration cones)
# B3 menus. Projected 3D sprites (upstream 7ecfc9d: perspective draws fill the view, call
# site 824C1558 draws the ring's icons, ring line and light chips): whole frame in menus, unchanged in a race.
0x824C1558 projected
# Full-screen quads built from the whole-screen rectangle (8222B8B0 +32, upstream 7ecfc9d "a quad that covers the whole
# layout must keep covering the whole wide frame", found here by caller instead of by vertex extents).
0x8243D528 stretch         # sub_8243D438 screen fade
0x8244C5BC stretch         # sub_8244C4B8 fade before the mode reset
0x8223A9EC stretch         # sub_8223A870 whole-screen quad
0x8281A9E0 center|solo     # movie player quad (sub_8281A650): movies keep 16:9 with black bars, whatever the title
                           # draws behind them (the intro plays over the dimmed title sky)
)";

inline bool parse_flags(std::string_view text,uint32_t& out) {
    out=0;
    while(!text.empty()) {
        const auto bar=text.find('|');const auto word=text.substr(0,bar);
        uint32_t flag=0;
        if(word=="center")flag=center; else if(word=="left")flag=left; else if(word=="right")flag=right;
        else if(word=="half")flag=half; else if(word=="stretch")flag=stretch; else if(word=="skip")flag=skip;
        else if(word=="backdrop")flag=backdrop; else if(word=="projected")flag=projected; else if(word=="follow")flag=follow; else if(word=="solo")flag=solo; else return false;
        out|=flag;
        if(bar==text.npos)break;
        text.remove_prefix(bar+1);
        if(text.empty())return false;
    }
    if(!out || ((out&left) && (out&right)))return false;
    return true;
}
// Parses the table, sorted by site. Returns false (with the failing line number) on a malformed line or a duplicate.
inline bool parse_rules(std::string_view text,std::vector<Rule>& rules,size_t* bad_line=nullptr) {
    rules.clear();size_t number=0;
    while(!text.empty()) {
        ++number;
        const auto end=text.find('\n');auto line=text.substr(0,end);
        text.remove_prefix(end==text.npos?text.size():end+1);
        if(const auto hash=line.find('#');hash!=line.npos)line=line.substr(0,hash);
        std::array<std::string_view,4> fields{};size_t count=0;
        while(!line.empty()) {
            const auto start=line.find_first_not_of(" \t\r");if(start==line.npos)break;
            line.remove_prefix(start);const auto stop=line.find_first_of(" \t\r");
            if(count==fields.size()){if(bad_line)*bad_line=number;return false;}
            fields[count++]=line.substr(0,stop);line.remove_prefix(stop==line.npos?line.size():stop);
        }
        if(!count)continue;
        Rule rule;
        const auto site=fields[0];
        if(count<2 || count>3 || site.size()!=10 || !site.starts_with("0x") ||
           std::from_chars(site.data()+2,site.data()+site.size(),rule.site,16).ptr!=site.data()+site.size() || (rule.site&3) ||
           !parse_flags(fields[1],rule.one_player) || (count==3 && !parse_flags(fields[2],rule.two_players))) {
            if(bad_line)*bad_line=number;return false;
        }
        if(count==2)rule.two_players=rule.one_player;
        rules.push_back(rule);
    }
    std::sort(rules.begin(),rules.end(),[](const Rule& a,const Rule& b){return a.site<b.site;});
    for(size_t i=1;i<rules.size();++i)if(rules[i].site==rules[i-1].site){if(bad_line)*bad_line=0;return false;}
    return true;
}
inline const Rule* find_rule(std::span<const Rule> rules,uint32_t site) {
    const auto i=std::lower_bound(rules.begin(),rules.end(),site,[](const Rule& r,uint32_t s){return r.site<s;});
    return i!=rules.end() && i->site==site ? &*i : nullptr;
}
// The shared 2D drawer layer (return addresses inside it, innermost first): sprite drawer 824C06E0 (DrawVerticesUP
// returns to 824C08A4), its callers, the node drawer (recursive) and the tree root, the textured-quad path, and the
// text drawer.
inline constexpr std::array<uint32_t,17> shared_layer{0x824C08A4,0x824C0C88,0x824C0D78,0x824AC17C,0x824AC1C8,
                                                      0x824AD1A0,0x824AE4F0,0x824C6A04,0x8223CED8,
                                                      // the text drawer (glyph quads) and its callers (W3 probe)
                                                      0x824A7510,0x824A6984,0x824A69A8,0x824A5360,0x824A4684,0x824A4AA4,
                                                      0x824A4478,0x824A460C};
inline bool shared(uint32_t site) { return std::find(shared_layer.begin(),shared_layer.end(),site)!=shared_layer.end(); }
// The model draw scene objects go through (82809528, called by 82806C64 and 82226B4C): not the element itself, so the element is
// the scene's own caller above it (On Your Gear's board-spin icon, 82238560). Unlike the shared 2D layer it is no UI.
inline constexpr std::array<uint32_t,3> model_layer{0x82809528,0x82806C64,0x82226B4C};
inline bool model(uint32_t site) { return std::find(model_layer.begin(),model_layer.end(),site)!=model_layer.end(); }

// The element of a draw from its return-address chain (innermost first): the first site outside the shared layer,
// and whether the draw went through that layer at all (a 2D UI draw).
struct Element { uint32_t site=0; bool ui=false; };
inline Element element(std::span<const uint32_t> chain) {
    Element e;
    uint32_t model_site=0;
    for(const uint32_t site:chain) {
        if(shared(site)){e.ui=true;continue;}
        if(model(site)){if(!model_site)model_site=site;continue;}
        e.site=site;break;
    }
    if(!e.site)e.site=model_site; // a chain that ends in the model draw: the model draw is its element
    return e;
}

// Per-draw layout word, carried in the recorded draw command's value (0 = the draw as issued; always 0 at 16:9).
// bits 0..3 operations, bits 8..9 anchor, bits 16..29 the guest back-buffer width the layout refers to (the race
// buffer is narrower than the W-wide native target), bits 32..63 the logical width W as a float.
enum Operation : uint64_t {
    race_view=1,  // a title 880/1280 view at x=0 in the widened race buffer stands for the whole buffer
    sub_area=2,   // then drawn into a 16:9 area of that buffer (fraction 1280/W), anchored by bits 8..9
    wrap=4,       // menu backdrop: two passes covering the whole wide frame around a 1280 view (see wrap_pass)
    wide_clear=8, // clear: the whole native target instead of the 1280 view (menu sides, depth for the backdrop)
    menu=16,      // B3: a draw in a 1280 (or 880, `narrow`) menu view of the W-wide buffer: anchor_full maps the view
                  // onto the whole frame (3D, backdrop, fades), anchor_center onto the centred 16:9 screen (2D)
    narrow=32,    // B3: that menu view is the title's 880 view (shown as 16:9 by the console's scaler)
    view_1280=64, // B3: the race_view is the title's 1280 view of the race buffer: it too stands for the whole buffer
    follow_sprite=128, // B3: rule `follow`; bits 16..29 hold the sprite's layout centre + follow_bias, not a width
};
inline constexpr int follow_bias=4096;
enum Anchor : uint32_t { anchor_center=0, anchor_left=1, anchor_right=2, anchor_full=3 };
constexpr uint64_t pack(uint64_t operations,uint32_t anchor,uint32_t logical,uint32_t reference=0) {
    return operations|(uint64_t(anchor&3)<<8)|(uint64_t(reference&16383)<<16)|(uint64_t(std::bit_cast<uint32_t>(float(logical)))<<32);
}
constexpr uint32_t reference_of(uint64_t word) { return uint32_t(word>>16)&16383; }
// Bits a valid layout word may use (the renderer ignores any other value).
inline constexpr uint64_t layout_bits=0xFFFFFFFF3FFF03FFull;
constexpr uint32_t anchor_of(uint64_t word) { return uint32_t(word>>8)&3; }
constexpr float logical_of(uint64_t word) { return std::bit_cast<float>(uint32_t(word>>32)); }

// x' = offset + scale * x, in guest pixels of the bound target.
struct Affine { double offset=0, scale=1; double operator()(double x) const { return offset+scale*x; } };
// The transform of a draw into a target `target_width` guest pixels wide (or the word's reference width, the part of
// the target the guest uses). pass 1 is the second backdrop pass. `visible` is the part of the logical width the
// window shows (aspect.h visible_width, 0 = all of it): edge anchors move in to its edges.
inline Affine transform(uint64_t word,double target_width,int pass=0,double visible=0) {
    Affine t;
    const double logical=logical_of(word);
    if((word&follow_sprite) && logical>1280) {
        // A whole race-buffer view B: the sprite is drawn at the 16:9 area's scale A/B, and its layout centre c lands
        // where the whole-width view puts it, c/1280*B (so the offset is c/1280*(B-A)).
        const double buffer=race_width(uint32_t(logical)),area=buffer*1280/logical,centre=double(reference_of(word))-follow_bias;
        t.scale=area/buffer;t.offset=centre/1280*(buffer-area);
        return t;
    }
    if(reference_of(word))target_width=reference_of(word);
    if(!(word&(7|menu)) || !(logical>1280))return t;
    if(word&menu) {
        // B3 menu view [0, view) of the W-wide buffer: the whole frame [0, W) or the centred 16:9 screen.
        const double view=(word&narrow)?880:1280;
        if(anchor_of(word)==anchor_full){t.scale=target_width/view;return t;}
        t.scale=1280/view;t.offset=(target_width-1280)/2;
        return t;
    }
    if(word&wrap) {
        // A 1280 view at x=0 shows the centre of a W-wide backdrop: pass 0 draws it W wide starting at -(W-1280)/2,
        // which also fills [1280, 1280+(W-1280)/2) with the backdrop's right part; pass 1 puts its left part at
        // [1280+(W-1280)/2, W). The presenter reassembles left | centre | right (wrap_regions).
        const double side=(logical-1280)/2;
        t.scale=logical/1280;t.offset=pass?1280+side:-side;
        return t;
    }
    if(word&race_view)t.scale=target_width/((word&view_1280)?1280:880);
    if(word&sub_area) {
        const double fraction=1280/logical,area=target_width*fraction;
        const double margin=visible>0 && visible<logical?target_width*(logical-visible)/(2*logical):0;
        const double start=anchor_of(word)==anchor_left?margin:anchor_of(word)==anchor_right?target_width-area-margin:(target_width-area)/2;
        t.offset=start;t.scale*=fraction;
    }
    return t;
}
struct Span { double x=0, width=0; };
inline Span apply(const Affine& t,Span s) { const double a=t(s.x),b=t(s.x+s.width);return {a,b-a}; }

// Presentation of a 1280 view with a wrapped backdrop, as fractions of the W-wide buffer: the source x range of
// the left bar, centre and right bar (in screen order). A window showing only `visible` of W loses the outer part
// of each bar.
struct Region { double x=0, width=0; };
inline std::array<Region,3> wrap_regions(double logical,double visible=0) {
    const double side=(logical-1280)/2,cut=visible>=1280 && visible<logical?(logical-visible)/2:0;
    return {Region{(1280+side+cut)/logical,(side-cut)/logical},Region{0,1280/logical},Region{1280/logical,(side-cut)/logical}};
}

// The rule applied to a draw. `race` is a whole-buffer (or title 880/1280) view of the widened race buffer, `menu`
// a 1280 view at x=0 of a wide buffer. Returns the layout word (0 for no change).
struct Classified { uint64_t word=0; uint32_t site=0, flags=0; bool ui=false; };
inline Classified classify(std::span<const Rule> rules,std::span<const uint32_t> chain,bool race,bool title_view,
                           bool menu,bool ui_center,uint32_t logical,uint32_t buffer) {
    Classified c;
    if(logical<=1280 || (!race && !menu))return c;
    const auto e=element(chain);c.site=e.site;c.ui=e.ui;
    const Rule* rule=find_rule(rules,e.site);
    c.flags=rule?rule->one_player:(e.ui?uint32_t(center):0u);
    if(c.flags&skip)return c;
    if(menu) {
        if(c.flags&backdrop)c.word=pack(wrap,anchor_center,logical,buffer);
        return c;
    }
    uint64_t operations=title_view?race_view:0;
    uint32_t anchor=anchor_center;
    if(!(c.flags&(stretch|backdrop)) && (c.flags&(center|left|right|half|follow))) {
        operations|=sub_area;
        if(!ui_center)anchor=(c.flags&left)?anchor_left:(c.flags&right)?anchor_right:anchor_center;
    }
    c.word=operations?pack(operations,anchor,logical,buffer):0;
    return c;
}
// B3: the word of a `follow` sprite (rule table) of a whole race-buffer view, from its centre in layout pixels.
inline uint64_t follow_word(double centre,uint32_t logical) {
    const int biased=int(std::lround(std::clamp(centre,-double(follow_bias),12000.0)))+follow_bias;
    return pack(follow_sprite,anchor_center,logical,uint32_t(biased));
}
// B3: the word of a `half` sprite (upstream ad12749 by_half): the edge of the half of the 1280 layout it is in.
inline uint64_t half_word(double centre,uint32_t logical,uint32_t buffer) {
    return pack(sub_area,centre<640?anchor_left:anchor_right,logical,buffer);
}
// The centre x of a sprite's vertices (a quad as a strip, fan, list of 4 or 2 triangles: left and right corners weigh
// the same in the first 4 or 6 vertices). Reads at most 6 vertices; only for `follow` and `half` rules.
template<class ReadX> inline bool sprite_centre(uint32_t count,ReadX&& read_x,double& centre) {
    if(count!=4 && count!=6)return false;
    double sum=0;
    for(uint32_t i=0;i<count;++i){const float x=read_x(i);if(!std::isfinite(x))return false;sum+=x;}
    centre=sum/count;
    return true;
}
// B3: a 3D draw of a whole race-buffer view outside a race whose camera is 16:9 (story scenes): into the centred area.
inline uint64_t center_in_race_buffer(uint64_t word,bool title_view,uint32_t logical,uint32_t buffer) {
    return pack((title_view?uint64_t(race_view):0)|sub_area|(word&view_1280),anchor_center,logical,buffer);
}

// B3 menus: a draw in a 1280/880 view at x=0 of the W-wide buffer. The 2D layout goes to the centred 16:9 screen; the 3D
// (W/720 cameras, hor+) goes across the whole frame with the backdrop, so nothing 3D is squeezed or cut at the 16:9 edges
// (upstream 7ecfc9d menu backdrop semantics, decided here per element instead of per vertex). Per element:
//   skip -> unchanged; stretch and backdrop -> whole frame; left/right/center/half/follow -> centred;
//   unlisted: drawn through the shared 2D layer, or pixel-space (VTE off: movies, loading pictures) -> centred;
//   projected, and anything else unlisted (perspective 3D through the viewport transform) -> whole frame with a wide
//   camera; a 16:9 camera (`camera_wide` false: some pages' cameras are, see GuestDevice::camera_wide) -> centred, where
//   its aspect is right.
inline Classified classify_menu(std::span<const Rule> rules,std::span<const uint32_t> chain,bool narrow_view,
                                bool pixel_space,uint32_t logical,uint32_t buffer,bool camera_wide=true) {
    Classified c;
    if(logical<=1280)return c;
    const auto e=element(chain);c.site=e.site;c.ui=e.ui;
    const Rule* rule=find_rule(rules,e.site);
    c.flags=rule?rule->one_player:0u;
    if(c.flags&skip)return c;
    bool whole;
    if(c.flags&(stretch|backdrop))whole=true;
    else if(c.flags&projected)whole=camera_wide;
    else if(c.flags&(center|left|right|half|follow))whole=false;
    else whole=!e.ui && !pixel_space && camera_wide;
    c.word=pack(menu|(narrow_view?uint64_t(narrow):0),whole?anchor_full:anchor_center,logical,buffer);
    return c;
}
}
