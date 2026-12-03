// SPDX-License-Identifier: GPL-3.0-or-later
// S5B-P1 interpolation unit tests: blend rules, bone-outlier rule, take-next camera, fallback decisions, pacing math
// and the re-submission plan built from a synthetic recorder stream. No GPU.
#include "live/interp.h"
#include "live/photo_probe.h"
#include "live/race_state.h"
#include "live/pacing_driver.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <fstream>

using namespace core::live;
using namespace core::live::interp;
namespace cap=core::capture;

static int failures=0;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x);++failures;}}while(0)
static bool approx(double a,double b,double eps=1e-4){return std::abs(a-b)<=eps;}
static const double deg=3.14159265358979/180;

static M4 rot_y(double a){Rot r;r.angle=std::abs(a);r.ax=0;r.ay=a<0?-1:1;r.az=0;return rot_matrix(r,1);}
static M4 translate(double x,double y,double z){M4 m=ident();m[0][3]=x;m[1][3]=y;m[2][3]=z;return m;}
static double angle_between(const M4& a,const M4& b){M4 ai;inv(a,ai);Rot r;rotation(mul(b,ai),r);return r.angle;}
static bool same_m(const M4& a,const M4& b,double eps=1e-4){for(int i=0;i<4;++i)for(int j=0;j<4;++j)if(!approx(a[i][j],b[i][j],eps))return false;return true;}
static Table table(std::initializer_list<std::pair<const char*,std::pair<uint32_t,uint32_t>>> list) {
    Table t;for(auto& [n,rc]:list){t.entries.push_back({n,rc.first,rc.second,t.floats,rule_for(n)});t.floats+=4*rc.second;}return t;
}

static void test_photo_audit() {
    namespace a=photo::audit;
    for(unsigned endian=0;endian<4;++endian) {
        std::array<std::byte,16> bytes{};const unsigned swizzle=endian==1?1:endian==2?3:endian==3?2:0;
        const std::array<float,4> values{1.25f,-2,0.5f,3};
        for(unsigned i=0;i<16;++i)bytes[i^swizzle]=std::as_bytes(std::span(values))[i];
        const auto v=a::position(bytes,0,4,endian);for(unsigned i=0;i<4;++i)CHECK(v[i]==values[i]);
        CHECK(a::position(bytes,0,3,endian)[3]==1);
        bool rejected=false;try{a::position(bytes,4,4,endian);}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    }
    a::Evidence e;
    const auto is=[&](const char* name){return std::string_view(a::classify(e))==name;};
    CHECK(is("unknown"));e.submitted=true;e.target=a::Target::other_offscreen;CHECK(is("unknown"));
    e.target=a::Target::shadow_map;CHECK(is("expected-offscreen"));
    e.target=a::Target::scene_colour;e.depth_test=true;CHECK(is("unknown"));
    e.fullscreen=a::Fullscreen::no;CHECK(is("stuck-3d"));
    e.ui_identity=true;CHECK(is("unknown"));e.depth_test=false;CHECK(is("unknown"));
    e.depth_write=true;CHECK(is("unknown"));e.depth_write=false;e.ui_identity=false;
    e.target=a::Target::swap_ui;CHECK(is("stuck-3d")); // Non-depth/additive sprites must not disappear from the audit.
    e.target=a::Target::other_offscreen;CHECK(is("unknown"));
    e.fullscreen=a::Fullscreen::yes;CHECK(is("unknown"));
    e.target=a::Target::scene_colour;CHECK(is("unknown"));
    e.moved=true;CHECK(is("moved-suspect"));e.reflection_known=true;CHECK(is("moved-ok"));
    e.vs_suspect=true;CHECK(is("moved-suspect"));e.vs_suspect=false;e.ps_suspect=true;CHECK(is("moved-suspect"));
    e.ps_suspect=false;e.partial_palette=true;CHECK(is("moved-suspect"));
    e.submitted=false;e.target=a::Target::shadow_map;CHECK(is("unknown"));
    e.hidden=true;CHECK(is("hidden-2d"));
    CHECK(a::fullscreen({-1,-1,0},{1,1,0})==a::Fullscreen::yes);
    CHECK(a::fullscreen({-1,-1,0},{3,3,0})==a::Fullscreen::yes); // Fullscreen triangle.
    CHECK(a::fullscreen({-0.4,0.69,0},{-0.34,0.91,0})==a::Fullscreen::no); // Depth-tested HUD icon.
    CHECK(a::fullscreen({-0.68,-0.36,0},{-0.64,-0.19,0})==a::Fullscreen::no); // Additive flare.
    CHECK(a::fullscreen({-1,-1,0},{1-1e-5,1,0})==a::Fullscreen::yes);
    CHECK(a::fullscreen({-1,-1,0},{0.99,1,0})==a::Fullscreen::no);
    CHECK(a::fullscreen({NAN,-1,0},{1,1,0})==a::Fullscreen::unknown);

    photo::Shader shader(table({{"u_ModelViewBoneMatrix",{0,12}},{"u_ModelViewMatrix",{20,4}},
        {"u_ModelViewProjectionMatrix",{24,4}},{"u_ProjectionMatrix",{28,4}},
        {"gBillboardMatrix",{32,4}},{"cameraPosition",{36,1}},{"unusedView",{37,1}},
        {"g_olsSunDir",{38,1}},{"lensFlarePos",{39,1}},{"inverseView",{40,4}},{"u_Fog",{44,1}}}),1);
    const std::vector<sfr::shaders::ConstantRange> used{{0,36},{36,1},{38,7}};
    shader.use(used);std::array<float,1024> bank{};store(bank.data(),0,4,ident());
    auto bad=ident();bad[3][2]=2;store(bank.data(),8,4,bad);
    store(bank.data(),20,4,ident());store(bank.data(),24,4,ident());
    store(bank.data(),28,4,ident());
    const auto saved=bank;photo::Projection scene;
    const auto sample=photo::audit_sample(shader,bank.data(),scene,used);
    CHECK(std::memcmp(bank.data(),saved.data(),sizeof(bank))==0);
    CHECK(sample.palette_total==3 && sample.palette_zero==1 && sample.palette_affine==1 && sample.palette_nonaffine==1);
    CHECK(sample.first_nonaffine==2 && sample.first_nonaffine_matrix==a::matrix(bad));
    CHECK(sample.mv_affine=="1" && sample.mvp_affine=="1" && sample.p_affine=="1");
    CHECK(sample.decision.find("P row3=0 0 0 1")!=std::string::npos);
    bank[32]=std::numeric_limits<float>::quiet_NaN();
    CHECK(photo::audit_sample(shader,bank.data(),scene,used).palette_nonaffine==1);bank=saved;
    for(const auto* name:{"gBillboardMatrix","cameraPosition","lensFlarePos","inverseView","u_Fog","u_ModelViewMatrix:","u_ModelViewProjectionMatrix:"})CHECK(sample.vs_suspects.find(name)!=std::string::npos);
    for(const auto* name:{"u_ModelViewBoneMatrix:","g_olsSunDir","unusedView"})CHECK(sample.vs_suspects.find(name)==std::string::npos);
    // Only the verified shadow-projector rows are patched; the remaining texture matrices stay suspect.
    photo::Shader rider(table({{"u_TextureMatrix",{116,16}}}),0x44CF78CC2CA135EBull);
    CHECK(!photo::audit_sample(rider,bank.data(),scene,std::array<sfr::shaders::ConstantRange,1>{{{116,12}}}).vs_suspects.empty());
    CHECK(photo::audit_sample(rider,bank.data(),scene,std::array<sfr::shaders::ConstantRange,1>{{{128,4}}}).vs_suspects.empty());

    const auto path="photo-audit-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".csv";
    {
        a::Session session(path,"route,\"tag\"");a::Key key;key.vs=1;key.ps=2;key.reason="moved";
        session.record(key,10,sample);session.record(key,10,{});session.record(key,11,{});
        CHECK(session.entries.at(key).draws==3 && session.entries.at(key).frames==2);
        CHECK(session.entries.at(key).sample.first_nonaffine==2);
        session.flush();CHECK(session.entries.at(key).draws==0);
        session.record(key,11,{});CHECK(session.entries.at(key).frames==0); // Never double-count a frame across a flush.
        session.record(key,12,{});CHECK(session.entries.at(key).frames==1);
        for(unsigned i=0;i<100;++i){auto other=key;other.vs=100+i;session.record(other,12,{});}
        CHECK(session.entries.size()==101); // No 60-shader cap.
        for(unsigned i=0;i<15;++i){auto other=key;
            switch(i){case 0:other.ps++;break;case 1:other.reason="screen_space";break;case 2:other.target="shadow-map";break;
            case 3:other.geometry="UP";break;case 4:other.primitive++;break;case 5:other.depth=2;break;case 6:other.blend[0]++;break;case 7:other.stage="course:1d";break;
            case 8:other.blend_factor[0]++;break;case 9:other.write_mask[0]++;break;case 10:other.classification="moved-suspect";break;
            case 11:other.palette_partial=true;break;case 12:other.blend_flags++;break;
            case 13:other.fullscreen=a::Fullscreen::yes;break;case 14:other.fullscreen=a::Fullscreen::no;break;}
            session.record(other,12,{});
        }
        CHECK(session.entries.size()==116);
        bool refused=false;try{a::Session duplicate(path);}catch(const std::runtime_error&){refused=true;}CHECK(refused);
    }
    std::ifstream in(path);std::string text((std::istreambuf_iterator<char>(in)),{});in.close();
    CHECK(text.find("\"route,\"\"tag\"\"\"")!=std::string::npos);
    CHECK(std::count(text.begin(),text.end(),'\n')==118); // Header + first flush + 116 final delta rows.
    CHECK(text.find("\"fullscreen\"")!=std::string::npos && text.find("\"yes\"")!=std::string::npos);
    std::filesystem::remove(path);
    photo::Probe disabled({});CHECK(!disabled.audit);
    CHECK(!disabled.draw(1,2,bank.data(),photo::Reason::none,false,true));
    CHECK(std::memcmp(bank.data(),saved.data(),sizeof(bank))==0 && disabled.left_shaders.empty());
    {
        disabled.audit=std::make_unique<a::Session>(path);disabled.pause(true);
        disabled.audit->record({},1,{});disabled.pause(false);
        CHECK(disabled.audit->entries.begin()->second.draws==0);
        disabled.pause(true);disabled.camera(true,photo::parse("1,0,0,0,0,0"));
        disabled.audit->record({},2,{});disabled.camera(false,{});
        CHECK(disabled.audit->entries.begin()->second.draws==0);
        disabled.audit.reset();
    }
    std::filesystem::remove(path);
}

__declspec(noinline) static void audit_bench_draw(bool enabled,photo::audit::Session& session,const photo::Shader& shader,
    const std::array<float,1024>& bank,const std::vector<sfr::shaders::ConstantRange>& used,uint64_t frame,unsigned draw) {
    if(!enabled)return;
    namespace a=photo::audit;
    const auto vs=bank,ps=bank;photo::Projection projection;
    auto sample=photo::audit_sample(shader,vs.data(),projection,used);
    sample.ps_suspects=photo::audit_sample(shader,ps.data(),projection,used,true).vs_suspects;
    sample.offset=a::matrix(translate(double(frame),0,0));sample.vte=a::hex(63);sample.layout=a::hex(0);
    sample.site=a::hex(0x82000000)+":"+a::hex(0x82000004);sample.target_handles=a::numbers(std::array{1,2,3,4,5});
    sample.target_extent=a::numbers(std::array{3440,1440});sample.texture_hashes="slot0:"+a::hex(draw)+";";
    sample.clip_bbox=a::numbers(std::array{-1.,-1.,0.,1.})+" / "+a::numbers(std::array{1.,1.,1.,1.});
    sample.ndc_bbox=sample.clip_bbox;sample.w_range="1 1";sample.submission="submitted";
    a::Key key;key.vs=draw;key.ps=2;key.reason="none";key.target="scene-colour";key.geometry="nonindexed";
    key.stage="course:1d";key.classification="moved-suspect";key.depth=6;key.primitive=4;
    session.record(std::move(key),frame,std::move(sample));
}
static void test_audit_cost() {
    namespace a=photo::audit;
    a::Sampler gate;auto offset=translate(1,0,0);
    CHECK(!gate.begin(false,false,offset,0) && !gate.begin(true,true,offset,0));
    CHECK(gate.begin(true,false,offset,0) && gate.enabled);
    CHECK(!gate.begin(true,false,offset,10) && !gate.enabled);offset=translate(2,0,0);
    CHECK(gate.begin(true,false,offset,10));offset=translate(3,0,0);
    CHECK(!gate.begin(true,false,offset,13.99) && gate.begin(true,false,offset,14));
    CHECK(!gate.begin(false,false,offset,20));CHECK(gate.begin(true,false,offset,21));
    photo::Shader shader(table({{"u_ModelViewBoneMatrix",{0,192}},{"u_ModelViewMatrix",{192,4}},
        {"u_ModelViewProjectionMatrix",{196,4}},{"u_ProjectionMatrix",{200,4}},{"gBillboardMatrix",{204,4}},{"u_Fog",{208,1}}}),1);
    const std::vector<sfr::shaders::ConstantRange> used{{0,209}};shader.use(used);
    std::array<float,1024> bank{};for(unsigned i=0;i<208;i+=4)store(bank.data(),i,4,ident());
    const auto run=[&](bool sampled,unsigned frames) {
        const auto path="photo-audit-cost-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".csv";
        double ms=0;unsigned sampled_frames=0;
        {
            a::Session session(path);const auto start=std::chrono::steady_clock::now();
            for(unsigned frame=0;frame<frames;++frame) {
                const bool enabled=!sampled || session.sampler.begin(true,false,translate(frame+1,0,0),double(frame)/60);
                sampled_frames+=enabled;
                for(unsigned draw=0;draw<1000;++draw)audit_bench_draw(enabled,session,shader,bank,used,frame,draw);
            }
            session.flush();ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            CHECK(session.entries.size()==1000);
            for(const auto& [key,entry]:session.entries)CHECK(entry.last_frame==(sampled?frames-240:frames-1));
        }
        std::filesystem::remove(path);
        std::printf("audit benchmark: %s frames=%u draws/frame=1000 sampled=%u total=%.3f ms average=%.6f ms/frame\n",sampled?"sampled":"every-frame",frames,sampled_frames,ms,ms/frames);
        return ms/frames;
    };
    const double before=run(false,8),after=run(true,960);
    CHECK(after<before); // CPU construction, keys, aggregation and CSV; no GPU or guest vertex memory.
}

static void test_photo_hidden() {
    using photo::Reason;using photo::audit::Fullscreen;
    photo::Probe probe({photo::parse("1,0,0,0,0,0")});probe.pause(true);
    probe.shaders[1]=photo::Shader(table({{"gWvpMtx",{0,4}}}),0x76F50C904858ACA3ull);
    std::array<float,1024> bank{};store(bank.data(),0,4,ident());const auto saved=bank;
    const auto draw=[&](Reason reason,Fullscreen full=Fullscreen::no,bool resolved=false) {
        const auto hidden=probe.hidden;
        CHECK(!probe.draw(1,2,bank.data(),reason,true,true,nullptr,nullptr,nullptr,full,resolved));
        CHECK(bank==saved);return probe.hidden!=hidden;
    };
    for(bool on:{false,true}) { // Neither F9 state is real photo mode.
        probe.index=on?1:0;
        CHECK(!draw(Reason::ui_layout) && !draw(Reason::screen_space));
    }
    for(const auto& offset:{photo::Offset{},photo::parse("1,0,0,0,0,0")}) {
        probe.camera(true,offset);
        for(auto reason:{Reason::ui_layout,Reason::screen_space,Reason::none}) {
            CHECK(draw(reason)); // none becomes screen_space from the affine MVP.
            CHECK(!draw(reason,Fullscreen::yes)); // Composite, even without a resolved input.
            CHECK(!draw(reason,Fullscreen::no,true));
            CHECK(!draw(reason,Fullscreen::unknown));
        }
        CHECK(!draw(Reason::light_camera) && !draw(Reason::offscreen));
    }
    CHECK(probe.hidden==6 && probe.draws==probe.hidden+probe.left+probe.moved);
    CHECK(probe.left_shaders.at(probe.shaders[1].hash).reasons[unsigned(Reason::hidden_2d)]==6);
    // The HUD's shader hash can also draw moving particles; never use the hash as the hide rule.
    probe.shaders[1]=photo::Shader(table({{"u_ModelViewBoneMatrix",{0,4}}}),0x76F50C904858ACA3ull);
    CHECK(probe.draw(1,2,bank.data(),Reason::none,true,true,nullptr,nullptr,nullptr,Fullscreen::no));
    CHECK(probe.moved==1 && probe.hidden==6);bank=saved;
    probe.camera(false,{});CHECK(!draw(Reason::ui_layout) && !draw(Reason::screen_space));
    probe.pause(false);CHECK(!draw(Reason::ui_layout));
    CHECK(probe.hidden==6);probe.end(60);CHECK(!probe.hidden);
}

static void test_modes() {
    CHECK(parse_mode("")==0 && parse_mode("off")==0 && parse_mode("0")==0 && parse_mode("on")==live_on && live_on!=0);
    bool threw=false;try{parse_mode("vrr");}catch(const std::exception&){threw=true;}CHECK(threw);
    threw=false;try{parse_mode("2");}catch(const std::exception&){threw=true;}CHECK(threw);
}
static void test_affine() {
    const M4 a=mul(translate(1,2,-10),rot_y(5*deg)),b=mul(translate(0,0,1),mul(rot_y(10*deg),a));M4 out;
    CHECK(interp_affine(a,b,0.5,out)==Res::rigid);
    CHECK(approx(angle_between(a,out),5*deg,1e-6));
    CHECK(interp_affine(a,a,0.5,out)==Res::same && out==a);
    const M4 wide=mul(rot_y(90*deg),a);CHECK(interp_affine(a,wide,0.5,out)==Res::reject && out==a);
    M4 scaled=a;scaled[0][0]*=1.5;CHECK(interp_affine(a,scaled,0.5,out)==Res::lerp);
}
static void test_photo_probe() {
    photo::Projection projection;
    const auto patch=[&](const Table& t,const photo::Offset& o,float* bank,bool write) {
        return photo::patch(photo::Shader(t),o,bank,write,projection)==photo::Reason::none;
    };
    CHECK(photo::parse("0,0,0,0,0,0").zero);
    const auto offset=photo::parse("2,-3,4,0,0,0");
    CHECK(!offset.zero && offset.camera.valid && offset.camera.tx==2 && offset.camera.ty==-3 && offset.camera.tz==4);
    CHECK(approx(photo::parse("0,0,0,90,0,0").camera.rot.angle,90*deg));
    for(const auto text:{"","1,2,3,4,5","1,2,3,4,5,6,7","1,2,,4,5,6","nan,0,0,0,0,0","0,inf,0,0,0,0","1e40,0,0,0,0,0","0,0,0,0,0,1x"}) {
        bool threw=false;try{photo::parse(text);}catch(const std::exception&){threw=true;}CHECK(threw);
    }
    const auto offsets=photo::parse_offsets("0,0,0,0,0,0/2,-3,4,0,0,0/0,0,0,90,0,0");
    CHECK(offsets.size()==3 && offsets[0].zero && offsets[1].camera.tx==2 && offsets[1].camera.ty==-3 && offsets[1].camera.tz==4);
    CHECK(approx(offsets[2].camera.rot.angle,90*deg));
    std::string limit="0,0,0,0,0,0";
    for(unsigned i=1;i<16;++i)limit+="/0,0,0,0,0,0";
    CHECK(photo::parse_offsets(limit).size()==16);
    bool threw=false;try{photo::parse_offsets(limit+"/0,0,0,0,0,0");}catch(const std::exception&){threw=true;}CHECK(threw);
    for(const auto text:{"","/0,0,0,0,0,0","0,0,0,0,0,0/","0,0,0,0,0,0//0,0,0,0,0,0",
        "nan,0,0,0,0,0/0,0,0,0,0,0","0,0,0,0,0,0/1,2,3,4,5/0,0,0,0,0,0","0,0,0,0,0,0/0,0,0,0,0,1x"}) {
        bool threw=false;try{photo::parse_offsets(text);}catch(const std::exception&){threw=true;}CHECK(threw);
    }
    photo::Probe single(photo::parse_offsets("0,0,0,0,0,0"));
    CHECK(single.offsets.size()==1 && single.offsets[0].zero && single.index==0);
    single.step();CHECK(single.index==0 && single.wanted==1);single.end(1);CHECK(single.index==1);
    single.step();CHECK(single.index==1 && single.wanted==0);single.end(2);CHECK(single.index==0);
    const auto t=table({{"u_ModelViewMatrix",{0,3}},{"u_ModelViewProjectionMatrix",{4,4}},{"u_NormalMatrix",{8,3}},{"u_Fog",{12,1}}});
    std::array<float,1024> bank{};
    auto p=ident();p[0][0]=2;p[1][1]=3;p[2][2]=1.001;p[2][3]=-0.1;p[3][2]=1;p[3][3]=0;
    const auto mv=mul(translate(5,6,7),rot_y(90*deg));
    store(bank.data(),0,3,mv);store(bank.data(),4,4,mul(p,mv));store(bank.data(),8,3,rot_y(20*deg),3);
    bank[48]=std::bit_cast<float>(0x80000000u);bank[49]=std::bit_cast<float>(0x7FC01234u);
    const auto original=bank;
    photo::Probe playable({});playable.shaders[1]={t,1};playable.pause(true);
    CHECK(!playable.enabled && !playable.draw(1,0,bank.data(),photo::Reason::none,false,true));
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    playable.camera(true,offset);CHECK(playable.enabled && playable.draw(1,0,bank.data(),photo::Reason::none,false,true));
    CHECK(same_m(load(bank.data(),0,3),mul(offset.back,mv)));
    playable.camera(false,{});bank=original;
    CHECK(!playable.enabled && !playable.draw(1,0,bank.data(),photo::Reason::none,false,true));
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    CHECK(patch(t,photo::parse("0,0,0,0,0,0"),bank.data(),true));
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    CHECK(patch(t,offset,bank.data(),false));CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    CHECK(patch(t,offset,bank.data(),true));
    // Model point (1,2,3,1): MV -> (8,8,6,1); camera +(2,-3,4) -> (6,11,2,1).
    const auto moved=load(bank.data(),0,3),clip=load(bank.data(),4,4);
    for(unsigned row=0;row<4;++row) {
        const double point[4]={1,2,3,1},expected[4]={6,11,2,1};double actual=0,projected=0,want=0;
        for(unsigned col=0;col<4;++col){actual+=moved[row][col]*point[col];projected+=clip[row][col]*point[col];want+=p[row][col]*expected[col];}
        CHECK(approx(actual,expected[row]));CHECK(approx(projected,want));
    }
    CHECK(std::memcmp(bank.data()+32,original.data()+32,(1024-32)*sizeof(float))==0);
    bank=original;const auto rotation=photo::parse("0,0,0,90,0,0");CHECK(patch(t,rotation,bank.data(),true));
    CHECK(same_m(load(bank.data(),0,3),mul(rot_y(-90*deg),mv)));
    bank=original;store(bank.data(),4,4,mv);const auto ortho=bank;
    CHECK(!patch(t,offset,bank.data(),true));CHECK(std::memcmp(bank.data(),ortho.data(),sizeof(bank))==0);

    photo::Probe probe(photo::parse_offsets("1,0,0,0,0,0/2,0,0,0,0,0/3,0,0,0,0,0"));
    probe.shaders[1]={t,1};probe.pause(true);CHECK(probe.index==0);
    uint64_t frame=0;
    for(const unsigned next:{1u,2u,3u,0u,1u}) {
        const auto previous=probe.index;probe.step();CHECK(probe.index==previous && probe.wanted==next);
        bank=original;CHECK(probe.draw(1,0,bank.data(),photo::Reason::none,false,true)==(previous!=0));
        CHECK(same_m(load(bank.data(),0,3),mul(translate(-double(previous),0,0),mv)));
        probe.end(++frame);CHECK(probe.index==next && probe.seen_count==0);
        bank=original;CHECK(probe.draw(1,0,bank.data(),photo::Reason::none,false,true)==(next!=0));
        CHECK(same_m(load(bank.data(),0,3),mul(translate(-double(next),0,0),mv)));
        photo::Shader skipped;
        for(unsigned i=0;i<41;++i){skipped.hash=i;probe.skipped(skipped,"unknown");}
        CHECK(probe.seen_count==40);probe.end(++frame);CHECK(probe.seen_count==40);
        probe.pause(true);CHECK(probe.seen_count==40);
    }
    probe.pause(false);probe.pause(true);CHECK(probe.seen_count==0);
    photo::Shader skipped;probe.skipped(skipped,"unknown");probe.skipped(skipped,"unknown");CHECK(probe.seen_count==1);
    probe.step();probe.step();CHECK(probe.index==1 && probe.wanted==3);probe.end(++frame);CHECK(probe.index==3);
    probe.step();probe.step();CHECK(probe.index==3 && probe.wanted==1);probe.end(++frame);CHECK(probe.index==1);
}
static void test_photo_fov() {
    using photo::Reason;
    for(double degrees:{60.0,62.5,63.0}) {
        auto p=ident();p[1][1]=1/std::tan(degrees*deg/2);p[0][0]=p[1][1]/(3440.0/1440);
        p[2][2]=1.001;p[2][3]=-0.1;p[3][2]=1;p[3][3]=0;
        photo::Projection scene;CHECK(scene.set(p));CHECK(std::abs(scene.fov()-degrees)<1e-8);
        const auto view=mul(translate(3,4,5),rot_y(20*deg));
        const photo::Shader world(table({{"u_ModelViewMatrix",{0,4}},{"u_ModelViewProjectionMatrix",{4,4}}}),1);
        const photo::Shader skin(table({{"u_ModelViewBoneMatrix",{0,8}},{"u_ProjectionMatrix",{112,4}}}),2);
        for(const auto* shader:{&world,&skin}) {
            std::array<float,1024> bank{};store(bank.data(),0,4,view);
            store(bank.data(),4,4,shader==&skin?view:mul(p,view));store(bank.data(),112,4,p);
            bank[900]=std::bit_cast<float>(0x80000000u);bank[901]=std::bit_cast<float>(0x7FC01234u);
            const auto original=bank;
            CHECK(photo::patch(*shader,photo::offset({}),bank.data(),true,scene)==Reason::none);
            CHECK(std::memcmp(original.data(),bank.data(),sizeof(bank))==0);
            CHECK(photo::patch(*shader,photo::offset({},scene.fov()),bank.data(),true,scene)==Reason::none);
            CHECK(std::memcmp(original.data(),bank.data(),sizeof(bank))==0);
            for(double target:{10.0,20.0,35.0,90.0,100.0}) {
                bank=original;const auto offset=photo::offset({},target);
                CHECK(photo::patch(*shader,offset,bank.data(),true,scene)==Reason::none);
                const auto expected=scene.with_fov(target);
                CHECK(std::abs(expected[0][0]/expected[1][1]-scene.matrix[0][0]/scene.matrix[1][1])<1e-12);
                CHECK(std::abs(expected[0][0]/expected[1][1]-p[0][0]/p[1][1])<1e-6);
                photo::Projection changed;CHECK(changed.set(expected));CHECK(std::abs(changed.fov()-std::clamp(target,20.0,90.0))<1e-8);
                CHECK(same_m(load(bank.data(),shader==&skin?112:4,4),shader==&skin?expected:mul(expected,view)));
                CHECK(std::memcmp(original.data(),bank.data(),4*4*sizeof(float))==0);
                CHECK(std::memcmp(original.data()+900,bank.data()+900,2*sizeof(float))==0);
            }
            bank=original;const auto offset=photo::offset({5,-2,-3,30,20,-10},35);
            CHECK(photo::patch(*shader,offset,bank.data(),true,scene)==Reason::none);
            CHECK(same_m(load(bank.data(),shader==&skin?0:4,4),shader==&skin?mul(offset.back,view):mul(scene.with_fov(35),mul(offset.back,view))));
            auto suspect=*shader;suspect.suspects.push_back({{180,4},"u_InverseProjectionMatrix:180+4",true});suspect.note_unpatched();
            bank=original;CHECK(photo::patch(suspect,offset,bank.data(),true,scene)==Reason::projection_dependency);
            CHECK(std::memcmp(original.data(),bank.data(),sizeof(bank))==0);
            photo::Probe probe({});probe.shaders[1]=*shader;probe.pause(true);probe.camera(true,offset);
            for(const auto reason:{Reason::light_camera,Reason::offscreen,Reason::ui_layout}) {
                bank=original;CHECK(!probe.draw(1,0,bank.data(),reason,false,true));CHECK(std::memcmp(original.data(),bank.data(),sizeof(bank))==0);
            }
        }
    }
}
static void test_photo_scene() {
    using photo::Reason;
    const auto zero=photo::parse("0,0,0,0,0,0"),offset=photo::parse("5,-2,-3,30,20,-10");
    auto p=ident();p[0][0]=2;p[1][1]=3;p[2][2]=1.001;p[2][3]=-0.1;p[3][2]=1;p[3][3]=0;
    photo::Projection projection;CHECK(projection.set(p));
    const photo::Shader skin(table({{"u_ModelViewBoneMatrix",{0,8}},{"u_ModelViewBoneNormalMatrix",{8,6}},
        {"u_ModelViewProjectionMatrix",{16,4}},{"u_WorldMatrix",{20,4}}}),1);
    std::array<float,1024> bank{};
    const auto a=mul(translate(3,4,5),rot_y(20*deg)),b=mul(translate(-6,7,8),rot_y(-10*deg));
    store(bank.data(),0,4,a);store(bank.data(),4,4,b);
    store(bank.data(),8,3,rot_y(20*deg),3);store(bank.data(),11,3,rot_y(-10*deg),3);
    store(bank.data(),16,4,p);store(bank.data(),20,4,translate(100,200,300));
    bank[900]=std::bit_cast<float>(0x80000000u);bank[901]=std::bit_cast<float>(0x7FC01234u);
    const auto original=bank;
    CHECK(photo::patch(skin,zero,bank.data(),true,projection)==Reason::none);
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    CHECK(photo::patch(skin,offset,bank.data(),false,projection)==Reason::none);
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    CHECK(photo::patch(skin,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),0,4),mul(offset.back,a)));
    CHECK(same_m(load(bank.data(),4,4),mul(offset.back,b)));
    CHECK(same_m(load(bank.data(),8,3,3),mul(offset.rotation,rot_y(20*deg))));
    CHECK(same_m(load(bank.data(),11,3,3),mul(offset.rotation,rot_y(-10*deg))));
    // Both weighted bones move once; their projection and world/texture transforms stay unchanged.
    CHECK(same_m(mul(p,lerp(load(bank.data(),0,4),load(bank.data(),4,4),0.3)),mul(p,mul(offset.back,lerp(a,b,0.3)))));
    CHECK(std::memcmp(bank.data()+56,original.data()+56,(1024-56)*sizeof(float))==0);
    // A stale slot stays as it was, and the live bone beside it still moves.
    bank=original;bank[31]=0;const auto stale=load(bank.data(),4,4);
    CHECK(photo::patch(skin,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),0,4),mul(offset.back,a)));
    CHECK(same_m(load(bank.data(),4,4),stale));
    bank=original;bank[15]=0;bank[31]=0;const auto invalid=bank;
    CHECK(photo::patch(skin,offset,bank.data(),true,projection)==Reason::invalid_palette);
    CHECK(std::memcmp(bank.data(),invalid.data(),sizeof(bank))==0);
    bank=original;std::fill_n(bank.data()+16,16,0.0f);
    CHECK(photo::patch(skin,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),0,4),mul(offset.back,a)));
    CHECK(load(bank.data(),4,4)==M4{});

    const photo::Shader up(table({{"gWvpMtx",{16,4}}}),2);
    bank=original;
    CHECK(photo::patch(up,zero,bank.data(),true,projection)==Reason::none);
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    CHECK(photo::patch(up,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),16,4),mul(p,offset.back)));
    // A frozen CPU-built camera-space point is moved by inverse(C), including negative dz (forward).
    const auto forward=photo::parse("0,0,-3,0,0,0");bank=original;
    CHECK(photo::patch(up,forward,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),16,4),mul(p,translate(0,0,3))));
    // MVP-only dynamic/world-space geometry uses the same rule, with its own model-view recovered from P.
    bank=original;store(bank.data(),16,4,mul(p,a));
    CHECK(photo::patch(up,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),16,4),mul(p,mul(offset.back,a))));
    photo::Projection missing;bank=original;
    CHECK(photo::patch(up,offset,bank.data(),true,missing)==Reason::no_projection);
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    store(bank.data(),16,4,ident());const auto screen=bank;
    CHECK(photo::patch(up,offset,bank.data(),true,projection)==Reason::screen_space);
    CHECK(std::memcmp(bank.data(),screen.data(),sizeof(bank))==0);

    const photo::Shader blob(table({{"u_ModelViewMatrix",{0,4}},{"u_ModelViewProjectionMatrix",{16,4}}}),3);
    auto flat=a;for(unsigned i=0;i<3;++i)flat[i][1]=0;
    bank=original;store(bank.data(),0,4,flat);store(bank.data(),16,4,mul(p,flat));
    CHECK(photo::patch(blob,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),0,4),mul(offset.back,flat)));
    CHECK(same_m(load(bank.data(),16,4),mul(p,mul(offset.back,flat))));
    // Stream-fetched bones are outside the bank: move their final MVP once, leaving the fetched palette frozen.
    auto fetched=up;fetched.fetched_bones=true;bank=original;
    CHECK(photo::patch(fetched,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(mul(load(bank.data(),16,4),a),mul(p,mul(offset.back,a))));
    CHECK(std::memcmp(bank.data(),original.data(),16*16)==0);
    auto inactive=skin;
    const std::array<sfr::shaders::ConstantRange,1> used{{{16,4}}};inactive.use(used);
    CHECK(inactive.bones.count==0 && inactive.bone_normals.count==0 && inactive.mvp.count==4);
    bank=original;CHECK(photo::patch(inactive,offset,bank.data(),true,projection)==Reason::none);
    CHECK(same_m(load(bank.data(),16,4),mul(p,offset.back)));

    photo::Probe probe({zero,offset});probe.shaders[1]=skin;probe.shaders[2]=up;
    probe.pause(true);probe.index=probe.wanted=2;probe.projection=projection;
    bank=original;CHECK(probe.draw(1,0,bank.data(),Reason::none,false,true));
    bank=original;CHECK(probe.draw(2,0,bank.data(),Reason::none,true,false));
    CHECK(probe.moved==2 && probe.up_moved==1 && probe.bones==1 && probe.hidden==0);
    for(const auto reason:{Reason::light_camera,Reason::ui_layout,Reason::screen_space,Reason::offscreen}) {
        bank=original;CHECK(!probe.draw(1,0,bank.data(),reason,true,true));
        CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    }
    CHECK(probe.shadow==1 && probe.left==4 && probe.draws==probe.moved+probe.left+probe.hidden);
    CHECK(probe.left_shaders.at(1).draws==4 && probe.left_shaders.at(1).up==4);
    probe.index=probe.wanted=1;bank=original;
    CHECK(!probe.draw(1,0,bank.data(),Reason::none,false,true));
    CHECK(!probe.draw(2,0,bank.data(),Reason::none,true,true));
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
    // Both the left list and CSV retain counts beyond the former 60-line output limit.
    for(unsigned i=3;i<70;++i) {
        probe.shaders[i]=photo::Shader({},i);
        CHECK(!probe.draw(i,0,bank.data(),Reason::none,false,true));
    }
    CHECK(probe.left_shaders.size()==69);
    probe.end(60);CHECK(probe.listed && probe.left_shaders.empty() && probe.left==0 && probe.moved==0);
    CHECK(!probe.draw(3,0,bank.data(),Reason::none,false,true));CHECK(probe.left_shaders.empty());
    probe.step();probe.end(61);CHECK(!probe.listed);
    probe.pause(false);bank=original;CHECK(!probe.draw(1,0,bank.data(),Reason::none,false,true));
    CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
}
static void test_photo_shadow() {
    using photo::Reason;
    const auto zero=photo::offset({}),offset=photo::offset({5,-2,-3,30,20,-10});
    auto p=ident();p[0][0]=0.8;p[0][2]=0.12;p[1][1]=1.7;p[2][2]=0.001;p[2][3]=0.1;p[3][2]=-1;p[3][3]=0;
    const auto view=mul(translate(3,4,-25),rot_y(20*deg));
    auto light=mul(translate(-2,3,7),rot_y(-35*deg));light[3]={0.01,0.02,0.03,1};
    for(uint64_t hash:{0xF50534A3751C9E13ull,0x5D44EE84E7E14113ull,0xE8ECEFD5EF7BD3ADull}) {
        const uint32_t mvp=hash==0xE8ECEFD5EF7BD3ADull?210:4,tex=mvp+4;
        const auto t=table({{"u_ModelViewMatrix",{0,4}},{"u_ModelViewProjectionMatrix",{mvp,4}},{"u_TextureMatrix",{tex,8}}});
        const photo::Shader receiver(t,hash);CHECK(receiver.shadow_projector.reg==tex+4 && receiver.shadow_projector.count==4);
        std::array<float,1024> bank{};
        store(bank.data(),0,4,view);store(bank.data(),mvp,4,mul(p,view));
        store(bank.data(),tex,4,translate(0.25,0.5,0));store(bank.data(),tex+4,4,light);
        bank[1000]=std::bit_cast<float>(0x80000000u);bank[1001]=std::bit_cast<float>(0x7FC01234u);
        const auto original=bank;
        photo::Projection scene;
        for(bool write:{false,true}) {
            CHECK(photo::patch(receiver,write?zero:offset,bank.data(),write,scene)==Reason::none);
            CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
        }
        photo::Probe probe({offset});probe.shaders[1]=receiver;probe.pause(true);
        CHECK(!probe.draw(1,0,bank.data(),Reason::none,false,true)); // Offset off, including projector bytes.
        CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
        probe.index=probe.wanted=1;
        for(auto excluded:{Reason::light_camera,Reason::ui_layout,Reason::screen_space,Reason::offscreen}) {
            CHECK(!probe.draw(1,0,bank.data(),excluded,true,true));
            CHECK(std::memcmp(bank.data(),original.data(),sizeof(bank))==0);
        }
        CHECK(probe.draw(1,0,bank.data(),Reason::none,false,true));
        CHECK(probe.moved==1 && probe.projected_shadow==1 && probe.hidden==0);
        CHECK(same_m(load(bank.data(),0,4),mul(offset.back,view)));
        CHECK(same_m(load(bank.data(),mvp,4),mul(p,mul(offset.back,view))));
        // This is the receiver VS's actual light-coordinate path, before its projective divide.
        const auto frozen=mul(light,view),moved=mul(load(bank.data(),tex+4,4),load(bank.data(),0,4));
        CHECK(same_m(moved,frozen));
        CHECK(!same_m(mul(light,load(bank.data(),0,4)),frozen)); // Reproduces the old screen-locked shadow.
        CHECK(same_m(load(bank.data(),tex+4,4),mul(light,offset.forward)));
        for(unsigned i=0;i<bank.size();++i)if(i>=16 && !(i>=4*mvp && i<4*(mvp+4)) && !(i>=4*(tex+4) && i<4*(tex+8)))
            CHECK(std::memcmp(&bank[i],&original[i],sizeof(float))==0);
        probe.end(60);CHECK(probe.projected_shadow==0);
        bank=original;bank[4*(tex+4)]=std::bit_cast<float>(0x7FC01234u);const auto invalid=bank;
        CHECK(photo::patch(receiver,offset,bank.data(),true,scene)==Reason::invalid_matrix);
        CHECK(std::memcmp(bank.data(),invalid.data(),sizeof(bank))==0);
        auto unused=receiver;const std::array<sfr::shaders::ConstantRange,2> used{{{0,4},{mvp,4}}};unused.use(used);
        CHECK(unused.shadow_projector.count==0);
        bank=original;CHECK(photo::patch(unused,offset,bank.data(),true,scene)==Reason::none);
        CHECK(std::memcmp(bank.data()+4*tex,original.data()+4*tex,8*16)==0);
        // The same constant names on arbitrary material/UI programs do not authorize a projector rewrite.
        CHECK(photo::Shader(t,0x76F50C904858ACA3ull).shadow_projector.count==0);
        CHECK(photo::Shader(table({{"u_TextureMatrix",{tex,6}}}),hash).shadow_projector.count==0);
    }
}
static void test_photo_lighting() {
    using photo::Reason;
    const auto zero=photo::offset({}),offset=photo::offset({5,-2,-3,30,20,-10});
    // The rider's actual register layout: palettes, P, three texture transforms, then the shadow projector.
    const photo::Shader skin(table({{"u_ModelViewBoneMatrix",{0,64}},{"u_ModelViewBoneNormalMatrix",{64,48}},
        {"u_ProjectionMatrix",{112,4}},{"u_TextureMatrix",{116,16}},{"g_olsSunDir",{204,1}}}),0x44CF78CC2CA135EBull);
    const auto ps_table=table({{"u_LightSource",{0,4}},{"g_hlGroundUp",{199,1}},{"g_olsSunDir",{204,1}},
        {"u_DualParaboloidMatrix",{216,3}},{"lightDirection1",{180,1}}});
    const photo::Shader pixel(ps_table,0x4853DAAF62D747EDull);
    CHECK(skin.shadow_projector.reg==128 && skin.shadow_projector.count==4);
    CHECK(pixel.dirs[1].reg==3 && pixel.dirs[1].count==1);
    std::array<float,1024> vs{},ps{};
    const auto a=mul(translate(3,4,-25),rot_y(20*deg)),b=mul(translate(-6,7,-20),rot_y(-10*deg));
    auto light=mul(translate(-2,3,7),rot_y(-35*deg));light[3]={0.01,0.02,0.03,1};
    store(vs.data(),0,4,a);store(vs.data(),4,4,b);
    store(vs.data(),64,3,rot_y(20*deg),3);store(vs.data(),67,3,rot_y(-10*deg),3);
    store(vs.data(),112,4,ident());
    for(unsigned r=116;r<128;r+=4)store(vs.data(),r,4,translate(0.25,0.5,0));
    store(vs.data(),128,4,light);vs[204*4]=1;
    ps[0]=ps[5]=ps[10]=1; // Unit RGB colors must never be mistaken for directions.
    ps[12]=2;ps[15]=0.25f;ps[199*4+1]=1;ps[199*4+3]=-0.0f;ps[204*4+2]=-1;
    ps[900]=std::bit_cast<float>(0x80000000u);ps[901]=std::bit_cast<float>(0x7FC01234u);
    const auto original_vs=vs,original_ps=ps;
    photo::Probe probe({zero,offset});probe.shaders[1]=skin;probe.shaders[2]=pixel;
    const std::vector<sfr::shaders::ConstantRange> used={{0,4},{180,1},{199,1},{204,1},{216,3}};
    const auto draw=[&](Reason excluded=Reason::none) {
        return probe.draw(1,2,vs.data(),excluded,false,true,nullptr,ps.data(),&used);
    };
    const auto unchanged=[&] {
        CHECK(std::memcmp(vs.data(),original_vs.data(),sizeof(vs))==0);
        CHECK(std::memcmp(ps.data(),original_ps.data(),sizeof(ps))==0);
    };
    CHECK(!draw());unchanged(); // Disabled.
    probe.pause(true);CHECK(!draw());unchanged(); // Offset off.
    probe.index=probe.wanted=1;CHECK(!draw());unchanged(); // Active zero offset.
    probe.index=probe.wanted=2;
    for(auto excluded:{Reason::light_camera,Reason::ui_layout,Reason::screen_space,Reason::offscreen}) {
        CHECK(!draw(excluded));unchanged();
    }
    CHECK(draw());CHECK(probe.projected_shadow==1 && probe.ps_dirs==3);
    const auto frozen=mul(light,lerp(a,b,0.3));
    const auto moved=mul(load(vs.data(),128,4),lerp(load(vs.data(),0,4),load(vs.data(),4,4),0.3));
    CHECK(same_m(moved,frozen)); // Every weighted skinned point keeps the same homogeneous light coordinates.
    CHECK(!same_m(mul(light,lerp(load(vs.data(),0,4),load(vs.data(),4,4),0.3)),frozen));
    CHECK(std::memcmp(vs.data()+112*4,original_vs.data()+112*4,16*16)==0); // P and all UV/reflection rows.
    CHECK(std::memcmp(ps.data(),original_ps.data(),3*16)==0);
    for(unsigned reg:{3u,199u,204u})for(unsigned i=0;i<3;++i) {
        double expected=0;for(unsigned j=0;j<3;++j)expected+=offset.rotation[i][j]*original_ps[reg*4+j];
        CHECK(approx(ps[reg*4+i],expected));
    }
    for(unsigned i=0;i<ps.size();++i)if(!(i>=12 && i<15) && !(i>=199*4 && i<199*4+3) && !(i>=204*4 && i<204*4+3))
        CHECK(std::memcmp(&ps[i],&original_ps[i],sizeof(float))==0); // W, NaN payloads and unknown matrices.
    CHECK(approx(vs[204*4],ps[12]/2) && approx(vs[204*4+1],ps[13]/2) && approx(vs[204*4+2],ps[14]/2));
    for(unsigned reg:{3u,199u}) {
        double before=0,after=0;
        for(unsigned i=0;i<3;++i){before+=original_vs[4*(64+i)]*original_ps[reg*4+i];after+=vs[4*(64+i)]*ps[reg*4+i];}
        CHECK(approx(before,after)); // N dot L and hemisphere shading stay invariant with the rotated bone normal.
    }
    CHECK(probe.left_shaders.at(pixel.hash).unpatched.find("lightDirection1:180+1")!=std::string::npos);
    CHECK(probe.left_shaders.at(pixel.hash).reasons[unsigned(Reason::none)]==1);
    // The very same PS on the next unmoved draw gets its original host bank, not the prior draw's upload.
    vs=original_vs;ps=original_ps;CHECK(!draw(Reason::ui_layout));unchanged();CHECK(probe.ps_dirs==3);
    vs[15]=0;vs[31]=0;const auto invalid_vs=vs;
    CHECK(!draw());CHECK(probe.ps_dirs==3);
    CHECK(std::memcmp(vs.data(),invalid_vs.data(),sizeof(vs))==0);
    CHECK(std::memcmp(ps.data(),original_ps.data(),sizeof(ps))==0);
    probe.end(60);CHECK(probe.ps_dirs==0);
    probe.pause(false);vs=original_vs;CHECK(!draw());unchanged();
    // Reflection must test the direction row itself, not just any overlap with LightSource's colors.
    auto inactive=pixel;inactive.use(std::array<sfr::shaders::ConstantRange,1>{{{0,3}}});
    CHECK(photo::patch_dirs(inactive,offset,ps.data())==0);unchanged();CHECK(inactive.unpatched.empty());
    CHECK(photo::patch_dirs(pixel,zero,ps.data())==0);unchanged();
    ps[12]=std::numeric_limits<float>::quiet_NaN();const auto invalid_ps=ps;
    CHECK(photo::patch_dirs(pixel,offset,ps.data())==2);
    CHECK(std::memcmp(ps.data()+12,invalid_ps.data()+12,16)==0);
    // Identical generic names/counts are insufficient evidence for another shader's UV-scroll matrix.
    const photo::Shader uv(table({{"u_ModelViewBoneMatrix",{0,64}},{"u_TextureMatrix",{116,16}}}),42);
    CHECK(uv.shadow_projector.count==0 && uv.unpatched.find("u_TextureMatrix")!=std::string::npos);
    vs=original_vs;photo::Projection scene;
    CHECK(photo::patch(uv,offset,vs.data(),true,scene)==Reason::none);
    CHECK(std::memcmp(vs.data()+116*4,original_vs.data()+116*4,16*16)==0);
}
static void test_blend_rules() {
    // mv c0..3, MVP c4..7, texture matrix c8, light dir c9, unknown c10
    const auto t=table({{"u_ModelViewMatrix",{0,4}},{"u_ModelViewProjectionMatrix",{4,4}},{"u_TextureMatrix",{8,1}},{"g_olsSunDir",{9,1}},{"u_Fog",{10,1}}});
    std::vector<float> av(1024,0),bv(1024,0),ov(1024,0),ap(1024,0),bp(1024,0),op(1024,0);
    M4 P=ident();P[0][0]=1.2;P[1][1]=0.7;P[2][2]=1.001;P[2][3]=-0.1;P[3][2]=1;P[3][3]=0;
    const M4 mva=translate(0,-1,-20),mvb=mul(rot_y(2*deg),mul(translate(0,0,0.8),mva));
    store(av.data(),0,4,mva);store(bv.data(),0,4,mvb);store(av.data(),4,4,mul(P,mva));store(bv.data(),4,4,mul(P,mvb));
    av[32]=0.9f;bv[32]=0.1f;av[33]=0.25f;bv[33]=0.5f;           // UV scroll wrapping 0.9 -> 1.1 (stored 0.1); plain step
    av[36]=1;bv[36]=0;bv[38]=1;                                   // sun dir x -> z
    av[40]=5;bv[40]=6;                                            // unknown constant: keep N
    ov=av;FrameCtx ctx;Counters st;
    blend_draw(&t,nullptr,av.data(),ap.data(),bv.data(),bp.data(),ctx,0.5,0,ov.data(),op.data(),&st);
    M4 expected;interp_affine(mva,mvb,0.5,expected);
    CHECK(same_m(load(ov.data(),0,4),expected));
    CHECK(same_m(load(ov.data(),4,4),mul(P,expected),1e-3));
    CHECK(approx(ov[32],1.0,1e-6) && st.c["texmat_wrap"]==1);
    CHECK(approx(ov[33],0.375,1e-6));
    CHECK(approx(ov[36],std::sqrt(0.5),1e-5) && approx(ov[38],std::sqrt(0.5),1e-5));
    CHECK(ov[40]==5);
    // t=0 reproduces N exactly for the matrices; naive mask lerps everything declared
    ov=av;blend_draw(&t,nullptr,av.data(),ap.data(),bv.data(),bp.data(),ctx,0.0,0,ov.data(),op.data(),nullptr);
    CHECK(same_m(load(ov.data(),0,4),mva,1e-5));
    ov=av;blend_draw(&t,nullptr,av.data(),ap.data(),bv.data(),bp.data(),ctx,0.5,naive,ov.data(),op.data(),nullptr);
    CHECK(approx(ov[40],5.5,1e-6));
}
static void test_bones() {
    // Four bones: three follow the body (+0.1 x), one limb rotates 20 deg about its own origin 3 units in front of the
    // camera (large view-space delta translation through the lever arm, small own step), one palette slot jumps 5 units.
    const auto t=table({{"u_ModelViewBoneMatrix",{0,20}}});
    std::vector<float> av(1024,0),bv(1024,0),ov(1024,0),p(1024,0);
    const M4 body=translate(0.1,0,0);
    for(int k=0;k<3;++k){const M4 a=translate(k*0.2,0,-3);store(av.data(),4*k,4,a);store(bv.data(),4*k,4,mul(body,a));}
    const M4 limb_a=translate(0,0.5,-3),limb_b=mul(translate(0.1,0.5,-3),rot_y(20*deg));
    store(av.data(),12,4,limb_a);store(bv.data(),12,4,limb_b);
    const M4 jump_a=translate(0,1,-3),jump_b=translate(5,1,-3);store(av.data(),16,4,jump_a);store(bv.data(),16,4,jump_b);
    FrameCtx ctx;Counters st;ov=av;
    blend_draw(&t,nullptr,av.data(),p.data(),bv.data(),p.data(),ctx,0.5,0,ov.data(),p.data(),&st);
    CHECK(approx(angle_between(limb_a,load(ov.data(),12,4)),10*deg,1e-5));         // limb keeps its own motion
    CHECK(same_m(load(ov.data(),16,4),mul(translate(0.05,0,0),jump_a),1e-5));       // reorder follows the body
    CHECK(st.c["bone_outlier_root"]==1 && st.c["bone_rigid"]==4);
    Counters v1;ov=av;
    blend_draw(&t,nullptr,av.data(),p.data(),bv.data(),p.data(),ctx,0.5,bones_v1,ov.data(),p.data(),&v1);
    CHECK(approx(angle_between(limb_a,load(ov.data(),12,4)),0,1e-6));               // V1 flattened the limb
    CHECK(v1.c["bone_outlier_root"]==2);
}
static void test_take_next() {
    const auto t=table({{"u_ModelViewMatrix",{0,4}},{"gWvpMtx",{4,4}}});
    std::vector<float> ov(1024,0);
    FrameCtx ctx;ctx.camera=decompose(mul(translate(0,0,1),rot_y(4*deg)));ctx.camera_n=100;
    M4 P=ident();P[0][0]=1.2;P[1][1]=0.7;P[2][2]=1.001;P[2][3]=-0.1;P[3][2]=1;P[3][3]=0;
    ctx.pa=P;ctx.pb=P;ctx.pa_valid=ctx.pb_valid=true;
    const M4 mvb=translate(3,0,-12);store(ov.data(),0,4,mvb);store(ov.data(),4,4,mul(P,mvb));
    take_next_draw(&t,ctx,0.5,ov.data(),nullptr);
    M4 ci;inv(power(ctx.camera,1),ci);const M4 back=mul(power(ctx.camera,0.5),ci);
    CHECK(same_m(load(ov.data(),0,4),mul(back,mvb),1e-5));
    CHECK(same_m(load(ov.data(),4,4),mul(P,mul(back,mvb)),1e-3));
    // Ortho HUD matrix: unchanged
    std::vector<float> hud(1024,0);M4 ortho=ident();ortho[0][0]=2.0/1280;ortho[1][1]=-2.0/720;ortho[0][3]=-1;ortho[1][3]=1;
    const auto th=table({{"gWvpMtx",{0,4}}});store(hud.data(),0,4,ortho);auto copy=hud;
    take_next_draw(&th,ctx,0.5,hud.data(),nullptr);CHECK(hud==copy);
}
static Summary step(double yaw_deg,double tz,double pair=1.0,double p11=0.7,double prev_p11=0.7) {
    Summary s;s.has_prev=true;s.pair_rate=pair;s.cam.valid=true;s.cam.votes=300;s.cam.d=decompose(mul(translate(0,0,tz),rot_y(yaw_deg*deg)));
    s.p_valid=s.prev_p_valid=true;s.p11=p11;s.prev_p11=prev_p11;return s;
}
static void test_policy() {
    CHECK(decide(step(0.6,1.6),step(0.62,1.7))==Reason::blend);                 // corner (V1 corner 0.55-0.62 deg/frame)
    CHECK(decide(step(2.6,1.0),step(6.0,1.0))==Reason::camera_accel);           // fov_swing pitch jump
    CHECK(decide(step(1.9,1.6),step(1.9,1.6))==Reason::blend);                  // fov_recover steady
    CHECK(decide(step(0,1.6),step(0,1.6,0.82))==Reason::pairing);               // cut / event start
    CHECK(decide(step(0,1.6),step(40,1.6))==Reason::camera_cut);
    CHECK(decide(step(0,1.0),step(0,5.0))==Reason::camera_accel);               // translation jump
    CHECK(decide(step(0,1,1,1.257,1.140),step(0,1,1,1.389,1.257))==Reason::blend);   // fov_fast: steady +10 %
    CHECK(decide(step(0,1,1,1.921,1.715),step(0,1,1,1.921,1.921))==Reason::fov_accel); // fov_swing: +12 % -> 0 %
    Summary none;CHECK(decide(step(0,1),none)==Reason::no_previous);
    auto r=step(0,1);r.resized=true;CHECK(decide(step(0,1),r)==Reason::resized);
    auto few=step(10,1);few.cam.votes=5;CHECK(decide(step(0,1),few)==Reason::blend); // camera untrusted: no camera checks
    CHECK(std::string(reason_name(Reason::fov_accel))=="fov_accel");
    // S5B-P3 racing gate: blend only between two racing frames; menus override for diagnosis; then the policy.
    const auto ok=step(0.6,1.6),okb=step(0.62,1.7),bad=step(2.6,1.0),badb=step(6.0,1.0);
    CHECK(decide_live(ok,okb,true,true,false,true)==Reason::blend);
    CHECK(decide_live(ok,okb,false,true,false,true)==Reason::not_racing);     // race just started
    CHECK(decide_live(ok,okb,true,false,false,true)==Reason::not_racing);     // race just ended (results, menus)
    CHECK(decide_live(ok,okb,false,false,false,true)==Reason::not_racing);
    CHECK(decide_live(ok,okb,false,false,true,true)==Reason::blend);          // CORE_LIVE_INTERP_MENUS=1
    CHECK(decide_live(bad,badb,true,true,false,true)==Reason::camera_accel);  // policy still applies in races
    CHECK(decide_live(bad,badb,true,true,false,false)==Reason::blend);        // CORE_LIVE_INTERP_FALLBACK=0
    CHECK(decide_live(bad,badb,false,true,false,false)==Reason::not_racing);  // ...but never outside races
    CHECK(decide_live(ok,none,true,true,false,false)==Reason::no_previous);
    CHECK(std::string(reason_name(Reason::not_racing))=="not_racing");
}
// ---------------------------------------------------------------- synthetic stream through Tracker + build
struct Stream {
    std::vector<cap::Command> c;std::vector<std::byte> b;
    uint32_t put(const void* p,size_t n){const auto at=uint32_t(b.size());b.resize(at+n);std::memcpy(b.data()+at,p,n);return at;}
    void device(uint32_t address,const std::vector<uint32_t>& be_words){std::vector<uint32_t> w;for(auto v:be_words)w.push_back(_byteswap_ulong(v));c.push_back({cap::Op::device,put(w.data(),4*w.size()),uint32_t(4*w.size()),address,0x7000});}
    void floats(uint32_t address,const M4& m){std::vector<uint32_t> w;for(int r=0;r<4;++r)for(int k=0;k<4;++k)w.push_back(std::bit_cast<uint32_t>(float(m[r][k])));device(address,w);}
    void bytes(uint32_t address,uint64_t value,std::vector<std::byte> d){c.push_back({cap::Op::bytes,put(d.data(),d.size()),uint32_t(d.size()),address,value});}
    void draw(uint32_t up_draw,uint32_t up=0){cap::payload::Draw d{{0x82000000u,0x82000100u},0x7000,4,0,4,0,0,up,up?8u:0u,up_draw};c.push_back({cap::Op::draw,put(&d,sizeof(d)),sizeof(d),0,0});}
    void observer(uint32_t object,const std::vector<std::byte>& container){
        cap::payload::Event e{};e.site={0x824ED770,0};e.result=object;e.shader_size=uint32_t(container.size());
        std::vector<std::byte> p(sizeof(e)+container.size());std::memcpy(p.data(),&e,sizeof(e));std::memcpy(p.data()+sizeof(e),container.data(),container.size());
        c.push_back({cap::Op::observer,put(p.data(),p.size()),uint32_t(p.size()),0,0});}
};
static std::vector<std::byte> container(const char* name,uint32_t reg,uint32_t count) {
    std::vector<std::byte> b(128);const auto be=[&](size_t at,uint32_t v){v=_byteswap_ulong(v);std::memcpy(b.data()+at,&v,4);};
    be(16,32);be(36+12,1);be(36+16,24);be(60,40);be(64,(2u<<16)|reg);be(68,count<<16);std::memcpy(b.data()+76,name,std::strlen(name)+1);
    return b;
}
static M4 decode(const Entry& e,const cap::Command& c){M4 m{};for(int i=0;i<16;++i){uint32_t v;std::memcpy(&v,e.bytes.data()+c.offset+4*i,4);m[i/4][i%4]=std::bit_cast<float>(_byteswap_ulong(v));}return m;}
static void test_tracker_plan() {
    CHECK(parse_table(container("u_ModelViewMatrix",0,4)).entries.size()==1);
    Tracker tr(3);
    const M4 a=translate(0,0,-10),b=mul(translate(0.5,0,0),a);
    for(int f=1;f<=2;++f) {
        Stream s;if(f==1)s.observer(0x1000,container("u_ModelViewMatrix",0,4));
        s.device(vs_word,{0x1000});s.floats(vs_base,f==1?a:b);
        s.bytes(0x100000,1,std::vector<std::byte>(64,std::byte{0x11}));       // physical write: never re-applied
        s.draw(0);
        s.bytes(0x5000,0,std::vector<std::byte>(32,std::byte(f)));            // UP vertices (frame-specific)
        s.device(fetch_base,{0x1000u+uint32_t(f),0});s.draw(1,0x5000);
        tr.record(s.c,s.b);tr.end_frame(f);
    }
    const auto& fb=*tr.latest();const auto* fa=tr.before(fb);
    CHECK(fa && fa->id==1 && fb.id==2 && fb.draws.size()==2);
    CHECK(fb.summary.has_prev && approx(fb.summary.pair_rate,1.0) && fb.pair_from_prev==std::vector<int>({0,1}));
    CHECK(fb.summary.cam.valid && approx(fb.summary.cam.d.tx,0.5,1e-5));
    const auto ctx=context(tr,*fa,fb,fb.pair_from_prev);
    std::vector<Entry> plan;Counters st;PlanStats ps;
    build(tr,*fa,fb,fb.pair_from_prev,ctx,0.5,0,plan,&st,&ps);
    CHECK(plan.size()==2 && plan[0].commands.size()>=1 && plan[0].commands[0].type==cap::Op::device && plan[0].commands[0].length==shadow_size);
    CHECK(ps.draws==2 && ps.overridden==2 && ps.taken==1);
    const auto& e=plan[1];bool physical=false;int draws=0;bool mv_ok=false,up_ok=false,fetch_ok=false;
    for(size_t i=0;i<e.commands.size();++i) {
        const auto& c=e.commands[i];
        if(c.type==cap::Op::bytes && c.value)physical=true;
        if(c.type==cap::Op::draw){++draws;cap::payload::Draw d;std::memcpy(&d,e.bytes.data()+c.offset,sizeof(d));if(d.up_draw)up_ok=up_ok && d.up==0x5000;}
        if(c.type==cap::Op::device && c.address==vs_base && c.length==16 && draws==0 && i+1<e.commands.size() && e.commands[i+1].type==cap::Op::draw) {
            float row[4];for(int k=0;k<4;++k){uint32_t v;std::memcpy(&v,e.bytes.data()+c.offset+4*k,4);row[k]=std::bit_cast<float>(_byteswap_ulong(v));}
            mv_ok=row[0]==1 && row[1]==0 && row[2]==0 && approx(row[3],0.25,1e-6); // only the changed register (translation row) is written
        }
        if(c.type==cap::Op::bytes && !c.value && c.address==0x5000 && draws==1)up_ok=e.bytes[c.offset]==std::byte(2);
        if(c.type==cap::Op::device && c.address==fetch_base && c.length==fetch_size && draws==1){uint32_t v;std::memcpy(&v,e.bytes.data()+c.offset,4);fetch_ok=_byteswap_ulong(v)==0x1002;}
    }
    CHECK(!physical);CHECK(draws==2);CHECK(mv_ok);CHECK(up_ok);CHECK(fetch_ok);
    // The take-next draw's constants (camera moved back by half a step) restore N afterwards.
    CHECK(st.c["draw_taken_next"]==1);
    // no_take_next: the UP draw keeps N's data (V1 behaviour)
    build(tr,*fa,fb,fb.pair_from_prev,ctx,0.5,no_take_next,plan,nullptr,&(ps={}));
    CHECK(ps.taken==0);
    Entry restore;tr.restore_current(restore);CHECK(restore.commands[0].length==shadow_size);
    // S5B-P2: in-place patch of recorded constant buffers (256 vec4 little-endian floats per stage).
    std::vector<std::byte> vs0(4096),vs1(4096);
    const auto expected_row=[&](const std::vector<std::byte>& buf){float r[4];std::memcpy(r,buf.data(),16);return r[0]==1 && r[1]==0 && approx(r[3],0.25,1e-6);};
    std::vector<ConstTarget> targets={{vs0.data(),nullptr},{vs1.data(),nullptr}};
    CHECK(patch_constants(tr,*fa,fb,fb.pair_from_prev,ctx,0.5,0,targets,4)==2);
    CHECK(expected_row(vs0));CHECK(expected_row(vs1));                  // the UP draw is blended too (take-next off)
    std::vector<std::byte> vs2(4096);std::vector<ConstTarget> one={{nullptr,nullptr},{vs2.data(),nullptr}};
    CHECK(patch_constants(tr,*fa,fb,std::vector<int>{0,-1},ctx,0.5,0,one,1)==0);   // unpaired / no buffer: untouched
    CHECK(std::all_of(vs2.begin(),vs2.end(),[](std::byte x){return x==std::byte{0};}));
    // Streamless tracker (live P2) keeps snapshots and pairing but no re-submittable entries.
    Tracker lean(3,false);
    for(int f=1;f<=2;++f){Stream s;if(f==1)s.observer(0x1000,container("u_ModelViewMatrix",0,4));s.device(vs_word,{0x1000});s.floats(vs_base,f==1?a:b);s.draw(0);lean.record(s.c,s.b);lean.end_frame(f);}
    CHECK(lean.latest()->entries.empty() && lean.latest()->draws.size()==1 && approx(lean.latest()->summary.cam.d.tx,0.5,1e-5));
}
// B5: same-key draws pair by on-screen position (origin, then unit-axis tips), with an implausible-jump guard.
static void test_position_pairing() {
    const auto run=[](const std::vector<std::vector<M4>>& frames,const PairOptions& o) {
        Tracker tr(3,false);tr.pair_options(o);
        for(size_t f=0;f<frames.size();++f) {
            Stream s;if(f==0)s.observer(0x2000,container("gWvpMtx",0,4));
            for(auto& m:frames[f]){s.device(vs_word,{0x2000});s.floats(vs_base,m);s.draw(1,0x5000);}
            tr.record(s.c,s.b);tr.end_frame(f+1);
        }
        return tr.latest()->pair_from_prev;
    };
    const auto at=[](double x,double y){M4 m=ident();m[0][3]=x;m[1][3]=y;return m;};
    // Three icons; the first one disappears and the others move a little.
    const std::vector<std::vector<M4>> ring={{at(-0.5,0),at(0,0),at(0.5,0)},{at(0.02,0),at(0.52,0)}};
    PairOptions order;order.position=false;order.max_jump=0;
    CHECK(run(ring,order)==std::vector<int>({0,1,-1}));            // V1: every icon pulled toward its neighbour
    PairOptions pos;pos.max_jump=0;
    CHECK(run(ring,pos)==std::vector<int>({-1,0,1}));
    // A new icon appears in front: still matched by position.
    CHECK(run({{at(0,0),at(0.5,0)},{at(-0.5,0),at(0.01,0),at(0.51,0)}},pos)==std::vector<int>({1,2}));
    // Equal positions keep the order pairing.
    CHECK(run({{at(0,0),at(0,0),at(0,0)},{at(0,0),at(0,0),at(0,0)}},pos)==std::vector<int>({0,1,2}));
    // Shared origin, different orientation (segments rotated about one centre): the axes decide.
    const M4 r1=rot_y(40*deg),r2=rot_y(80*deg),r3=rot_y(120*deg);
    auto s1=r1,s2=r2,s3=r3;for(auto* m:{&s1,&s2,&s3}){(*m)[2][3]=2;(*m)[3]={0,0,0.5,1};}
    const auto tilt=[](M4 m,double a){M4 r=mul(m,rot_y(a));return r;};
    CHECK(run({{s1,s2,s3},{tilt(s2,1*deg),tilt(s3,1*deg)}},pos)==std::vector<int>({-1,0,1}));
    // Jump guard: an ambiguous pair whose origin crosses half the screen is dropped (N's constants are kept).
    PairOptions guard;guard.max_jump=0.25;
    CHECK(run({{at(-0.8,0),at(0.9,0)},{at(-0.2,0)}},guard)==std::vector<int>({-1,-1}));
    CHECK(run({{at(-0.8,0),at(0.9,0)},{at(-0.75,0)}},guard)==std::vector<int>({0,-1}));
    // Unambiguous draws (one per key) are never judged.
    CHECK(run({{at(-0.8,0)},{at(0.8,0)}},guard)==std::vector<int>({0}));
    // pair_rate still counts the order pairing (fallback decisions unchanged).
    Tracker tr(3,false);tr.pair_options(guard);
    for(int f=0;f<2;++f){Stream s;if(!f)s.observer(0x2000,container("gWvpMtx",0,4));for(double x:f?std::vector<double>{-0.2}:std::vector<double>{-0.8,0.9}){s.device(vs_word,{0x2000});s.floats(vs_base,at(x,0));s.draw(1,0x5000);}tr.record(s.c,s.b);tr.end_frame(f+1);}
    CHECK(approx(tr.latest()->summary.pair_rate,0.5) && tr.latest()->summary.pair_rejected==1);
}
// Adaptive interpolation: blends go when frames stay behind, return only when they clearly fit, and never flicker.
static AdaptSample racing_frame(double period,double gpu=5,uint64_t steps=1) {AdaptSample s;s.period_ms=period;s.gpu_ms=gpu;s.steps=steps;s.racing=true;return s;}
static unsigned feed(Adapt& a,unsigned frames,double period,double gpu=5,uint64_t steps=1) {
    unsigned changes=0;for(unsigned i=0;i<frames;++i)changes+=a.update(racing_frame(period,gpu,steps))!=Adapt::Change::none;return changes;
}
static void test_adapt() {
    {Adapt a;CHECK(feed(a,5000,16.7)==0 && !a.real_only);}                      // on time: nothing happens
    {Adapt a;for(int i=0;i<200;++i)CHECK(a.update(racing_frame(5000))==Adapt::Change::none);CHECK(!a.real_only && !a.slow);} // loads and stalls say nothing
    {Adapt a;AdaptSample idle;idle.period_ms=40;for(int i=0;i<5000;++i)CHECK(a.update(idle)==Adapt::Change::none);CHECK(!a.real_only);} // menus, pause, loading
    {Adapt a;for(int i=0;i<2000;++i){CHECK(a.update(racing_frame(i%3?16.7:30))==Adapt::Change::none);}CHECK(!a.real_only);}  // occasional slow frames leak away
    {Adapt a;CHECK(feed(a,a.down_at-1,29.6,11.7)==0 && !a.real_only);CHECK(a.update(racing_frame(29.6,11.7))==Adapt::Change::to_real && a.real_only); // the i5 at 33.8 logic fps
        CHECK(feed(a,20000,16.7,11.7)==0 && a.real_only);}                     // 2 x 11.7 ms never fits a 16.7 ms frame: blends stay off
    {Adapt a;feed(a,a.down_at,29.6,11.7);CHECK(a.real_only);
        CHECK(feed(a,a.up_frames-1,16.7,5)==0 && a.real_only);                 // gpu is averaged, but 5 ms x 2 clearly fits soon
        CHECK(feed(a,200,16.7,5)==1 && !a.real_only);}
    {Adapt a;a.images=3;feed(a,a.down_at,29.6);CHECK(a.real_only);CHECK(feed(a,5000,16.7,5)==0 && a.real_only);CHECK(feed(a,5000,16.7,3)==1 && !a.real_only);} // 3 images of 5 ms do not fit, of 3 ms do
    {Adapt a;a.real_only=true;a.gpu=4;                                         // a hitch delays the return, no gpu reading blocks it
        CHECK(feed(a,100,16.7,4)==0 && a.fit==100);CHECK(a.update(racing_frame(30,4))==Adapt::Change::none && a.fit==70);
        a.update(racing_frame(16.7,20));for(int i=0;i<40 && a.gpu<=6.25;++i)a.update(racing_frame(16.7,20));CHECK(a.fit==0);}
    {Adapt a;feed(a,a.down_at-1,16.7,5,2);CHECK(!a.real_only);CHECK(a.update(racing_frame(16.7,5,2))==Adapt::Change::to_real); // a frame skip counts as behind
        CHECK(feed(a,1000,16.7,3,2)==0 && a.real_only);}                       // and keeps blends off while skipping lasts
    // A scene that only just fails: each return is undone quickly; the wait for the next return doubles up to the cap.
    {Adapt a;unsigned changes=0;const unsigned total=120000; // about 33 minutes of racing
        for(unsigned i=0;i<total;++i)changes+=a.update(a.real_only?racing_frame(16.7,5):racing_frame(25,5))!=Adapt::Change::none;
        CHECK(a.backoff==a.max_backoff);CHECK(a.hold_frames()==a.up_frames<<a.max_backoff);
        CHECK(changes<=60);                                                     // at most one round trip per 96 s at the cap
        // A return that holds resets the wait.
        a.real_only=false;a.backoff=a.max_backoff;a.blended=0;feed(a,a.relapse_frames,16.7,5);feed(a,a.down_at,25,5);CHECK(a.real_only && a.backoff==0);}
}
// The race proper from guest words (race_state.h).
static void test_race_running() {
    std::map<uint64_t,uint32_t> words;
    const auto run=[&]{return race_running([&](uint64_t address,unsigned)->std::optional<uint32_t> {const auto i=words.find(address);if(i==words.end())return {};return i->second;});};
    CHECK(!run());                                                            // unreadable
    words[0x83E52F8C]=0;CHECK(!run());                                        // no race object
    words[0x83E52F8C]=0x1000;CHECK(!run());words[0x1000+80]=0x2000;CHECK(!run());
    words[0x2000+2088]=0;
    for(uint32_t state:{0u,1u,5u,9u,12u,16u}){words[0x2000+8]=state;CHECK(!run());} // course loading, results
    words[0x2000+8]=10;CHECK(run());words[0x2000+8]=11;CHECK(run());          // countdown and racing
    words[0x2000+2088]=0x3000;CHECK(!run());                                  // pause owner unreadable
    words[0x3000+123]=1;CHECK(!run());words[0x3000+123]=0;CHECK(run());       // paused, then resumed
    words[0x1000+80]=3;CHECK(!run());                                         // not a pointer
}
// A light tracker frame keeps the shadow current; blending can restart from the next two full frames.
static void test_tracker_light() {
    Tracker tr(3,false);const M4 a=translate(0,0,-10),b=mul(translate(0.5,0,0),a),c=mul(translate(0.5,0,0),b),d=mul(translate(0.5,0,0),c);
    const auto frame=[&](int id,const M4* m,bool shader) {
        Stream s;if(shader)s.observer(0x1000,container("u_ModelViewMatrix",0,4));
        s.device(vs_word,{0x1000});if(m)s.floats(vs_base,*m);s.draw(0);tr.record(s.c,s.b);tr.end_frame(id);
    };
    frame(1,&a,true);frame(2,&b,false);CHECK(tr.latest()->summary.has_prev && tr.latest()->draws.size()==1);
    tr.light(true);frame(3,&c,false);                                         // the constants of the light frame still reach the shadow
    CHECK(tr.latest()->draws.empty() && !tr.latest()->summary.has_prev && !tr.latest()->summary.p_valid);
    tr.light(false);frame(4,nullptr,false);
    CHECK(tr.latest()->summary.has_prev && tr.latest()->pair_from_prev.empty() && approx(tr.latest()->summary.pair_rate,0));
    frame(5,&d,false);CHECK(tr.latest()->summary.has_prev && approx(tr.latest()->summary.pair_rate,1.0) && approx(tr.latest()->summary.cam.d.tx,0.5,1e-5));
}
static void test_pause_edges() {
    Summary a,b;b.has_prev=true;b.pair_rate=1;
    for(bool time:{false,true})for(bool menus:{false,true}) {
        PacingDriver pace;pace.display(144,PacingDriver::Source::forced);Adapt adapt;
        bool previous_paused=false;
        for(unsigned frame=1;frame<=240;++frame) {
            const bool paused=frame>=60 && frame<180;
            const auto reason=decide_live(a,b,!previous_paused,!paused,menus,true,previous_paused || paused);
            CHECK(reason==((previous_paused || paused)?Reason::not_racing:Reason::blend));
            adapt.update({paused?-1:1000.0/60,2,1,!paused});
            CHECK(!adapt.real_only && (!paused || (!adapt.slow && !adapt.fit)));
            if(time) {
                const double now=double(frame)/60;
                pace.logic_frame(now,frame,!paused);
                const auto plan=pace.plan(now,reason==Reason::blend,reason!=Reason::not_racing);
                if(previous_paused || paused)CHECK(plan.count==1 && plan.slots[0].real && plan.slots[0].t==1);
                for(unsigned i=0;i<plan.count;++i)CHECK(plan.slots[i].target>=now-0.02 && plan.slots[i].t>=0 && plan.slots[i].t<=1);
            }
            previous_paused=paused;
        }
    }
}
int main() {
    test_modes();test_affine();test_blend_rules();test_bones();test_take_next();test_policy();test_tracker_plan();test_position_pairing();
    test_adapt();test_race_running();test_tracker_light();test_pause_edges();test_photo_probe();test_photo_fov();test_photo_scene();test_photo_shadow();test_photo_lighting();test_photo_audit();test_audit_cost();test_photo_hidden();
    if(failures){std::fprintf(stderr,"live_interp_test: %d failure(s)\n",failures);return 1;}
    std::puts("live_interp_test: ok");return 0;
}
