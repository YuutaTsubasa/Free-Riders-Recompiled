// SPDX-License-Identifier: GPL-3.0-or-later
// W3 widescreen UI: rule table parsing and lookup, element identity from return-address chains, classification and
// the viewport layout math.
#include "live/ui_layout.h"
#include "live/menu_pointer.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live::ui;

static bool near(double a,double b) { return std::fabs(a-b)<1e-9; }

static void parsing() {
    std::vector<Rule> rules;size_t line=99;
    CHECK(parse_rules(default_rules,rules,&line));
    CHECK(rules.size()>=25);
    for(size_t i=1;i<rules.size();++i)CHECK(rules[i-1].site<rules[i].site);
    const auto* rings=find_rule(rules,0x82401C9C);CHECK(rings && rings->one_player==left && rings->two_players==left);
    const auto* speed=find_rule(rules,0x823F97E4);CHECK(speed && speed->one_player==right && speed->two_players==half);
    const auto* scene=find_rule(rules,0x828097D8);CHECK(scene && scene->one_player==backdrop);
    CHECK(!find_rule(rules,0x824C08A4) && !find_rule(rules,0));
    // Format: comments, blank lines, combined flags, a missing second column.
    CHECK(parse_rules("\n# c\n  0x82000010 center|stretch  # x\r\n0x82000004 skip right\n",rules,&line));
    CHECK(rules.size()==2 && rules[0].site==0x82000004 && rules[0].one_player==skip && rules[0].two_players==right);
    CHECK(rules[1].one_player==(center|stretch) && rules[1].two_players==(center|stretch));
    // Malformed lines report their number.
    const auto bad=[&](const char* text,size_t expected) {line=99;return !parse_rules(text,rules,&line) && line==expected;};
    CHECK(bad("0x82000004 sideways",1));
    CHECK(bad("\n0x8200000 left",2));          // short site
    CHECK(bad("0x82000006 left",1));           // misaligned
    CHECK(bad("0x82000004 left|right",1));     // contradictory
    CHECK(bad("0x82000004 left|",1));
    CHECK(bad("0x82000004",1));
    CHECK(bad("0x82000004 left right center",1));
    CHECK(bad("0x82000004 left\n0x82000004 right",0)); // duplicate
}
static void identity() {
    const std::array<uint32_t,5> hud{0x824C08A4,0x824C0C88,0x824AD1A0,0x82401C9C,0x82400000};
    auto e=element(hud);CHECK(e.ui && e.site==0x82401C9C);
    const std::array<uint32_t,2> scene{0x828097D8,0x82800000};
    e=element(scene);CHECK(!e.ui && e.site==0x828097D8);
    const std::array<uint32_t,2> only_layer{0x824C08A4,0x824AE4F0};
    e=element(only_layer);CHECK(e.ui && e.site==0);
    // Text goes through the glyph drawer; the label's own function is the identity (a COM tag: whole width).
    const std::array<uint32_t,7> label{0x824C08A4,0x824C6A04,0x824A7510,0x824A6984,0x824A5360,0x824A4684,0x82555550};
    e=element(label);CHECK(e.ui && e.site==0x82555550);
    const std::array<uint32_t,5> label2{0x824C08A4,0x824C6A04,0x824A7510,0x824A69A8,0x82555550};
    e=element(label2);CHECK(e.ui && e.site==0x82555550);
    std::vector<Rule> rules;CHECK(parse_rules(default_rules,rules));
    CHECK(classify(rules,label,true,false,false,false,2560,1762).word==pack(sub_area,anchor_center,2560,1762));
    // 823F9D8C is `half`: without its centre it stays in the middle; with it, the edge of its half (half_word).
    const std::array<uint32_t,4> speed{0x824C08A4,0x824C0D78,0x824AC1C8,0x823F9D8C};
    CHECK(classify(rules,speed,true,false,false,false,2560,1762).word==pack(sub_area,anchor_center,2560,1762));
    CHECK(half_word(1200,2560,1762)==pack(sub_area,anchor_right,2560,1762) && half_word(100,2560,1762)==pack(sub_area,anchor_left,2560,1762));
}
static void classification() {
    std::vector<Rule> rules;CHECK(parse_rules(default_rules,rules));
    const std::array<uint32_t,3> rings{0x824C08A4,0x824AD1A0,0x82401C9C};
    const std::array<uint32_t,3> map{0x824C08A4,0x824AD1A0,0x823EFF80};
    const std::array<uint32_t,2> other_ui{0x824C08A4,0x82555550};
    const std::array<uint32_t,1> scene{0x828097D8};
    const std::array<uint32_t,1> plain{0x82809528};
    // 16:9 never changes anything.
    CHECK(!classify(rules,rings,true,false,false,false,1280,880).word);
    // Edge: left/right anchors; unlisted UI stays centred; ui_align=center centres everything.
    auto c=classify(rules,rings,true,false,false,false,2560,1762);CHECK(c.word==pack(sub_area,anchor_left,2560,1762));
    c=classify(rules,map,true,false,false,false,2560,1762);CHECK(c.word==pack(sub_area,anchor_right,2560,1762));
    c=classify(rules,other_ui,true,false,false,false,2560,1762);CHECK(c.word==pack(sub_area,anchor_center,2560,1762) && c.flags==center);
    c=classify(rules,rings,true,false,false,true,2560,1762);CHECK(c.word==pack(sub_area,anchor_center,2560,1762));
    // A title 880 view in the race buffer also stands for the whole buffer.
    c=classify(rules,rings,true,true,false,false,2560,1762);CHECK(c.word==pack(race_view|sub_area,anchor_left,2560,1762));
    c=classify(rules,plain,true,true,false,false,2560,1762);CHECK(c.word==pack(race_view,anchor_center,2560,1762));
    c=classify(rules,plain,true,false,false,false,2560,1762);CHECK(!c.word);
    // The 3D scene: untouched in the race, wrapped as the backdrop of a menu.
    c=classify(rules,scene,true,false,false,false,2560,1762);CHECK(!c.word);
    c=classify(rules,scene,false,false,true,false,2560,2560);CHECK(c.word==pack(wrap,anchor_center,2560,2560));
    c=classify(rules,rings,false,false,true,false,2560,2560);CHECK(!c.word);
    // skip and stretch.
    std::vector<Rule> custom;CHECK(parse_rules("0x82401C9C skip\n0x823EFF80 stretch\n",custom));
    CHECK(!classify(custom,rings,true,false,false,false,2560,1762).word);
    CHECK(!classify(custom,map,true,false,false,false,2560,1762).word);
    CHECK(classify(custom,map,true,true,false,false,2560,1762).word==pack(race_view,anchor_center,2560,1762));
}
static void layout() {
    CHECK(near(logical_of(pack(sub_area,anchor_left,1720)),1720) && anchor_of(pack(sub_area,anchor_right,1720))==anchor_right);
    // Identity for an empty word or a 16:9 width.
    auto t=transform(0,1762);CHECK(near(t.offset,0) && near(t.scale,1));
    t=transform(pack(sub_area,anchor_left,1280),880);CHECK(near(t.offset,0) && near(t.scale,1));
    // W=2560, race buffer 1762: the 16:9 area is 881 px (1280 after the 1762->2560 presentation stretch).
    auto s=apply(transform(pack(sub_area,anchor_center,2560),1762),{0,1762});CHECK(near(s.x,440.5) && near(s.width,881));
    s=apply(transform(pack(sub_area,anchor_left,2560),1762),{0,1762});CHECK(near(s.x,0) && near(s.width,881));
    s=apply(transform(pack(sub_area,anchor_right,2560),1762),{0,1762});CHECK(near(s.x,881) && near(s.width,881));
    // An 880 title view first stands for the whole buffer, then goes into the area.
    s=apply(transform(pack(race_view,anchor_center,2560),1762),{0,880});CHECK(near(s.x,0) && near(s.width,1762));
    s=apply(transform(pack(race_view|sub_area,anchor_right,2560),1762),{0,880});CHECK(near(s.x,881) && near(s.width,881));
    // A 1280 race view keeps its projection scale (wider than the buffer, as on the console's 880 screen).
    s=apply(transform(pack(race_view,anchor_center,2560),1762),{0,1280});CHECK(near(s.width,1280*1762.0/880));
    // W=1720 (3440x1440): race 1182, area 1182*1280/1720.
    s=apply(transform(pack(sub_area,anchor_center,1720),1182),{0,1182});CHECK(near(s.width,1182*1280.0/1720) && near(s.x+s.width/2,591));
    // The reference width replaces the target width (the race uses 1762 of the 2560-wide native target).
    s=apply(transform(pack(sub_area,anchor_right,2560,1762),2560),{0,1762});CHECK(near(s.x,881) && near(s.width,881));
    CHECK(reference_of(pack(sub_area,0,2560,1762))==1762 && !(pack(wrap|sub_area|race_view|wide_clear,anchor_right,8192,16383)&~layout_bits));
    // Live crop: a window showing 1720 of 2560 moves the edge anchors in by 420/2560 of the target; centre stays.
    s=apply(transform(pack(sub_area,anchor_left,2560),1762,0,1720),{0,1762});CHECK(near(s.x,1762*420.0/2560) && near(s.width,881));
    s=apply(transform(pack(sub_area,anchor_right,2560),1762,0,1720),{0,1762});CHECK(near(s.x+s.width,1762-1762*420.0/2560));
    s=apply(transform(pack(sub_area,anchor_center,2560),1762,0,1720),{0,1762});CHECK(near(s.x,440.5));
    s=apply(transform(pack(sub_area,anchor_left,2560),1762,0,2560),{0,1762});CHECK(near(s.x,0));
    {   // Wrapped backdrop seen through 1920 of 2560: each bar loses its outer 320.
        const auto c=wrap_regions(2560,1920);
        CHECK(near(c[0].x,(1920.0+320)/2560) && near(c[0].width,320.0/2560) && near(c[2].x,0.5) && near(c[2].width,320.0/2560));
        CHECK(near(c[0].width+c[1].width+c[2].width,0.75));
    }
    // Menu backdrop around a 1280 view of a 2560 buffer: pass 0 covers [-640,1920), pass 1 [1920,4480).
    s=apply(transform(pack(wrap,0,2560),2560,0),{0,1280});CHECK(near(s.x,-640) && near(s.width,2560));
    s=apply(transform(pack(wrap,0,2560),2560,1),{0,1280});CHECK(near(s.x,1920) && near(s.width,2560));
    // Reassembly: buffer [1920,2560) is the backdrop's left 640, [0,1280) its centre, [1280,1920) its right 640.
    const auto r=wrap_regions(2560);
    CHECK(near(r[0].x,0.75) && near(r[0].width,0.25) && near(r[1].x,0) && near(r[1].width,0.5) && near(r[2].x,0.5) && near(r[2].width,0.25));
    CHECK(near(r[0].width+r[1].width+r[2].width,1));
    // The backdrop pixel at screen x (0..W) lands where the presenter reads it.
    for(double x:{0.0,100.0,639.0,640.0,1000.0,1919.0,1920.0,2559.0}) {
        const double clip=x/2560*2-1;                    // backdrop clip x, viewport [0,1280) maps clip -1..1
        const double guest=(clip+1)/2*1280;              // its guest x inside the 1280 view
        const double a=transform(pack(wrap,0,2560),2560,0)(guest),b=transform(pack(wrap,0,2560),2560,1)(guest);
        const double buffer=x<640?b:a;                   // the pass whose output lies inside [0,2560)
        CHECK(buffer>=0 && buffer<2560);
        const auto& region=x<640?r[0]:x<1920?r[1]:r[2];
        const double screen_start=x<640?0:x<1920?640:1920;
        CHECK(near(buffer/2560,region.x+(x-screen_start)/2560));
    }
}
static void menus() {
    std::vector<Rule> rules;CHECK(parse_rules(default_rules,rules));
    const std::array<uint32_t,3> ui2d{0x824C08A4,0x824AD1A0,0x82555550};
    const std::array<uint32_t,1> scene{0x828097D8},sprites{0x824C1558},movie{0x8281A9E0},model{0x82809528};
    // 16:9: nothing.
    CHECK(!classify_menu(rules,ui2d,false,false,1280,1280).word);
    // full: 2D centred; 3D, projected sprites and backdrop across the frame; pixel space and movies centred.
    CHECK(classify_menu(rules,ui2d,false,false,2560,2560).word==pack(menu,anchor_center,2560,2560));
    CHECK(classify_menu(rules,scene,false,false,2560,2560).word==pack(menu,anchor_full,2560,2560));
    CHECK(classify_menu(rules,model,false,false,2560,2560).word==pack(menu,anchor_full,2560,2560));
    CHECK(classify_menu(rules,model,false,true,2560,2560).word==pack(menu,anchor_center,2560,2560));
    CHECK(classify_menu(rules,sprites,false,false,2560,2560).word==pack(menu,anchor_full,2560,2560));
    CHECK(classify_menu(rules,movie,false,false,2560,2560).word==pack(menu,anchor_center,2560,2560));
    CHECK(classify_menu(rules,movie,false,false,2560,2560).flags==(center|solo));
    // 880 view flagged narrow.
    CHECK(classify_menu(rules,model,true,false,1720,1720).word==pack(menu|narrow,anchor_full,1720,1720));
    // stretch still covers the frame; skip leaves it.
    std::vector<Rule> custom;CHECK(parse_rules("0x82809528 stretch\n0x828097D8 skip\n",custom));
    CHECK(classify_menu(custom,model,false,false,2560,2560,false).word==pack(menu,anchor_full,2560,2560));
    CHECK(!classify_menu(custom,scene,false,false,2560,2560).word);
    // Layout: 1280 view of 2560 -> whole [0,2560) or centre [640,1920); 880 view of 1720 -> [0,1720) or [220,1500).
    auto s=apply(transform(pack(menu,anchor_full,2560,2560),2560),{0,1280});CHECK(near(s.x,0) && near(s.width,2560));
    s=apply(transform(pack(menu,anchor_center,2560,2560),2560),{0,1280});CHECK(near(s.x,640) && near(s.width,1280));
    s=apply(transform(pack(menu|narrow,anchor_full,1720,1720),1720),{0,880});CHECK(near(s.x,0) && near(s.width,1720));
    s=apply(transform(pack(menu|narrow,anchor_center,1720,1720),1720),{0,880});CHECK(near(s.x,220) && near(s.width,1280));
    // A sub-rectangle (scissor/viewport inside the view) maps with the same affine.
    s=apply(transform(pack(menu,anchor_center,2560,2560),2560),{100,200});CHECK(near(s.x,740) && near(s.width,200));
    CHECK(!(pack(menu|narrow|wide_clear|view_1280,anchor_full,8192,16383)&~layout_bits));
    // follow (COM tags), W=2560: B=1762, A=881. A sprite centred at layout 320 (B/4 from the left when whole):
    // scale 1/2, and its centre lands at 320/1280*1762 = 440.5.
    {
        const auto word=follow_word(320,2560);
        CHECK(!(word&~layout_bits) && (word&follow_sprite));
        const auto t=transform(word,2560);
        CHECK(near(t.scale,0.5));
        const double vx=t.offset,vw=t.scale*1762;
        CHECK(near(vx+320.0/1280*vw,440.5));
        // The screen centre stays, the sprite width is the centred area's.
        const auto m=transform(follow_word(640,2560),2560);
        CHECK(near(m.offset+640.0/1280*m.scale*1762,881));
        // W=1720: B=1182.
        const auto n=transform(follow_word(960,1720),1720);
        CHECK(near(n.scale,1280.0/1720));
        CHECK(near(n.offset+960.0/1280*n.scale*1182,960.0/1280*1182));
        // Off-screen centres stay representable.
        const auto o=transform(follow_word(-100,2560),2560);
        CHECK(near(o.offset+(-100.0)/1280*o.scale*1762,-100.0/1280*1762));
        double centre=0;
        CHECK(sprite_centre(4,[](uint32_t i){return i&1?120.0f:100.0f;},centre) && near(centre,110));
        CHECK(sprite_centre(6,[](uint32_t i){return (i==1||i==4||i==5)?120.0f:100.0f;},centre) && near(centre,110));
        CHECK(!sprite_centre(3,[](uint32_t){return 1.0f;},centre) && !sprite_centre(4,[](uint32_t){return std::nanf("");},centre));
        std::vector<Rule> table;CHECK(parse_rules(default_rules,table));
        const std::array<uint32_t,4> tag{0x824C08A4,0x824C0C88,0x824AC1C8,0x823FC474};
        CHECK(classify(table,tag,true,false,false,false,2560,1762).word==pack(sub_area,anchor_center,2560,1762)); // no centre: centred
    }
    // A 16:9 camera: projected and unlisted 3D centred, the backdrop still whole, fades still whole.
    CHECK(classify_menu(rules,sprites,false,false,2560,2560,false).word==pack(menu,anchor_center,2560,2560));
    CHECK(classify_menu(rules,model,false,false,2560,2560,false).word==pack(menu,anchor_center,2560,2560));
    CHECK(classify_menu(rules,scene,false,false,2560,2560,false).word==pack(menu,anchor_full,2560,2560));
    const std::array<uint32_t,4> fade{0x824C08A4,0x824C6A04,0x8223CED8,0x8243D528};
    CHECK(classify_menu(rules,fade,false,false,2560,2560,false).word==pack(menu,anchor_full,2560,2560));
    // The title's 1280 view of the race buffer stands for the whole buffer; 16:9-camera 3D goes to the centred area.
    s=apply(transform(pack(race_view|view_1280,anchor_center,2560,1762),2560),{0,1280});CHECK(near(s.x,0) && near(s.width,1762));
    s=apply(transform(center_in_race_buffer(pack(race_view|view_1280,0,2560,1762),true,2560,1762),2560),{0,1280});CHECK(near(s.x,440.5) && near(s.width,881));
    s=apply(transform(center_in_race_buffer(0,false,2560,1762),2560),{0,1762});CHECK(near(s.x,440.5) && near(s.width,881));
}
// Mouse pointer for the menu hand: the hand found for a point puts the title's cursor back on it, and a window pixel
// reaches the layout through the centred 16:9 area (also in a wide frame, where the menus' 2D is centred).
static void pointer() {
    namespace mp=core::live::menu_pointer;
    const auto near=[](double a,double b){return std::abs(a-b)<0.5;};
    for(float x:{0.0f,120.0f,640.0f,1124.0f,1280.0f})for(float y:{0.0f,68.0f,360.0f,460.0f,700.0f}) {
        const auto hand=mp::hand_for_cursor(x,y);const auto back=mp::cursor_for_hand(hand[0],hand[1]);
        CHECK(near(back[0],x) && near(back[1],y) && hand[0]>-0.5f && hand[0]<0.8f);
    }
    // Upstream's check points: Back (1124, 68) and Offline Mode (852, 460) on the main menu.
    CHECK(near(mp::cursor_for_hand(mp::hand_for_cursor(1124,68)[0],mp::hand_for_cursor(1124,68)[1])[0],1124));
    // A 1920x540 window (32:9) showing a 2560 frame: the centred 16:9 area is 960x540 starting at x 480.
    const auto area=core::live::centered_placement(1920,540,core::live::visible_width(1920,540,2560));
    CHECK(near(area.x,480) && near(area.width,960) && near(area.height,540));
    const auto at=mp::layout_point(480+480,270,area.x,area.y,area.width,area.height);CHECK(near(at[0],640) && near(at[1],360));
    mp::packed=0;CHECK(mp::read().serial==0);
    mp::publish(100,200);const auto a=mp::read();CHECK(a.serial==1 && near(a.x,100) && near(a.y,200));
    mp::publish(100,200);CHECK(mp::read().serial==1); // resting
    mp::publish(-50,900);const auto b=mp::read();CHECK(b.serial==2 && b.x==0 && b.y==720);
}
int main() {
    try { parsing(); identity(); classification(); layout(); menus(); pointer(); }
    catch(const std::exception& e) { std::cerr<<"live_ui_layout failed: "<<e.what()<<"\n"; return 1; }
    std::cout<<"live_ui_layout ok\n"; return 0;
}
