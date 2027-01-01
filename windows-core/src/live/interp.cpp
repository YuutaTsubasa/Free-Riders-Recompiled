// SPDX-License-Identifier: GPL-3.0-or-later
#include "interp.h"
#include "state.h"
#include <cstdlib>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <atomic>
#include <thread>
#include <tuple>

namespace core::live::interp {
namespace {
uint32_t be32(std::span<const std::byte> b,size_t at) {
    require(at+4<=b.size(),"interp be32 range");uint32_t v;std::memcpy(&v,b.data()+at,4);return _byteswap_ulong(v);
}
uint32_t phys(uint32_t a) {return a>=0xE0000000u?a-0xDFFFF000u:(a&0x1FFFFFFFu);}
template<class T> T pod(std::span<const std::byte> b) {require(b.size()>=sizeof(T),"interp short payload");T v;std::memcpy(&v,b.data(),sizeof(v));return v;}
void put_be(std::vector<std::byte>& out,const float* src,size_t count) {
    const size_t at=out.size();out.resize(at+4*count);
    for(size_t i=0;i<count;++i){const uint32_t v=_byteswap_ulong(std::bit_cast<uint32_t>(src[i]));std::memcpy(out.data()+at+4*i,&v,4);}
}
uint32_t append(std::vector<std::byte>& out,std::span<const std::byte> bytes) {
    const auto at=uint32_t(out.size());out.insert(out.end(),bytes.begin(),bytes.end());return at;
}
}

uint32_t parse_mode(std::string_view v) {
    if(v.empty() || v=="off" || v=="0")return 0;
    if(v=="on")return live_on;
    throw std::runtime_error("CORE_LIVE_INTERP must be on or off");
}

// ---------------------------------------------------------------- matrices
M4 ident() {M4 m{};for(int i=0;i<4;++i)m[i][i]=1;return m;}
M4 mul(const M4& a,const M4& b) {M4 r{};for(int i=0;i<4;++i)for(int j=0;j<4;++j){double s=0;for(int k=0;k<4;++k)s+=a[i][k]*b[k][j];r[i][j]=s;}return r;}
bool inv(const M4& m,M4& out) {
    double a[4][8];
    for(int i=0;i<4;++i)for(int j=0;j<8;++j)a[i][j]=j<4?m[i][j]:(j-4==i?1:0);
    for(int c=0;c<4;++c) {
        int p=c;for(int r=c+1;r<4;++r)if(std::abs(a[r][c])>std::abs(a[p][c]))p=r;
        if(std::abs(a[p][c])<1e-12)return false;
        if(p!=c)for(int j=0;j<8;++j)std::swap(a[p][j],a[c][j]);
        const double pv=a[c][c];for(int j=0;j<8;++j)a[c][j]/=pv;
        for(int r=0;r<4;++r)if(r!=c){const double f=a[r][c];if(f!=0)for(int j=0;j<8;++j)a[r][j]-=f*a[c][j];}
    }
    for(int i=0;i<4;++i)for(int j=0;j<4;++j)out[i][j]=a[i][j+4];
    return true;
}
M4 lerp(const M4& a,const M4& b,double t) {M4 r;for(int i=0;i<4;++i)for(int j=0;j<4;++j)r[i][j]=a[i][j]+t*(b[i][j]-a[i][j]);return r;}
M4 load(const float* bank,uint32_t reg,uint32_t rows,uint32_t cols) {
    M4 m=ident();
    for(uint32_t r=0;r<rows;++r)for(uint32_t c=0;c<4;++c)m[r][c]=c<cols?double(bank[4*(reg+r)+c]):(r==c?1:0);
    return m;
}
void store(float* bank,uint32_t reg,uint32_t rows,const M4& m,uint32_t cols) {
    for(uint32_t r=0;r<rows;++r)for(uint32_t c=0;c<cols;++c)bank[4*(reg+r)+c]=float(m[r][c]);
}
bool affine(const M4& m) {return std::abs(m[3][0])<1e-4 && std::abs(m[3][1])<1e-4 && std::abs(m[3][2])<1e-4 && std::abs(m[3][3]-1)<1e-4;}
bool rotation(const M4& d,Rot& out) {
    double err=0;
    for(int i=0;i<3;++i)for(int j=0;j<3;++j){double s=0;for(int k=0;k<3;++k)s+=d[k][i]*d[k][j];err=std::max(err,std::abs(s-(i==j)));}
    if(err>0.02)return false;
    const double tr=d[0][0]+d[1][1]+d[2][2];
    double w,x,y,z;
    if(tr>0){const double s=std::sqrt(tr+1)*2;w=s/4;x=(d[2][1]-d[1][2])/s;y=(d[0][2]-d[2][0])/s;z=(d[1][0]-d[0][1])/s;}
    else if(d[0][0]>d[1][1] && d[0][0]>d[2][2]){const double s=std::sqrt(1+d[0][0]-d[1][1]-d[2][2])*2;w=(d[2][1]-d[1][2])/s;x=s/4;y=(d[0][1]+d[1][0])/s;z=(d[0][2]+d[2][0])/s;}
    else if(d[1][1]>d[2][2]){const double s=std::sqrt(1+d[1][1]-d[0][0]-d[2][2])*2;w=(d[0][2]-d[2][0])/s;x=(d[0][1]+d[1][0])/s;y=s/4;z=(d[1][2]+d[2][1])/s;}
    else {const double s=std::sqrt(1+d[2][2]-d[0][0]-d[1][1])*2;w=(d[1][0]-d[0][1])/s;x=(d[0][2]+d[2][0])/s;y=(d[1][2]+d[2][1])/s;z=s/4;}
    if(w<0){w=-w;x=-x;y=-y;z=-z;}
    const double n=std::sqrt(x*x+y*y+z*z);
    out.angle=2*std::atan2(n,w);
    if(n>1e-12){out.ax=x/n;out.ay=y/n;out.az=z/n;}else{out.ax=0;out.ay=1;out.az=0;}
    return true;
}
M4 rot_matrix(const Rot& r,double t) {
    const double a=r.angle*t,c=std::cos(a),s=std::sin(a),C=1-c,x=r.ax,y=r.ay,z=r.az;
    M4 m=ident();
    m[0][0]=c+x*x*C;m[0][1]=x*y*C-z*s;m[0][2]=x*z*C+y*s;
    m[1][0]=y*x*C+z*s;m[1][1]=c+y*y*C;m[1][2]=y*z*C-x*s;
    m[2][0]=z*x*C-y*s;m[2][1]=z*y*C+x*s;m[2][2]=c+z*z*C;
    return m;
}
Delta decompose(const M4& d) {Delta r;if(!affine(d) || !rotation(d,r.rot))return r;r.valid=true;r.tx=d[0][3];r.ty=d[1][3];r.tz=d[2][3];return r;}
M4 power(const Delta& d,double t) {M4 m=rot_matrix(d.rot,t);m[0][3]=d.tx*t;m[1][3]=d.ty*t;m[2][3]=d.tz*t;return m;}
double tlen(const Delta& d) {return std::sqrt(d.tx*d.tx+d.ty*d.ty+d.tz*d.tz);}
Res interp_affine(const M4& a,const M4& b,double t,M4& out,Delta* used) {
    if(a==b){out=a;return Res::same;}
    M4 ai;if(!affine(a) || !affine(b) || !inv(a,ai)){out=lerp(a,b,t);return Res::lerp;}
    const auto d=decompose(mul(b,ai));
    if(!d.valid){out=lerp(a,b,t);return Res::lerp;}
    if(d.rot.angle>limits.max_angle || tlen(d)>limits.max_trans){out=a;return Res::reject;}
    if(used)*used=d;
    out=mul(power(d,t),a);return Res::rigid;
}

// ---------------------------------------------------------------- tables
Rule rule_for(std::string_view n) {
    if(n=="u_ModelViewMatrix")return Rule::mv;
    if(n=="u_NormalMatrix")return Rule::normal;
    if(n=="u_ModelViewProjectionMatrix" || n=="gWvpMtx")return Rule::proj;
    if(n=="u_ModelViewBoneMatrix")return Rule::bones;
    if(n=="u_ModelViewBoneNormalMatrix")return Rule::bone_normals;
    if(n=="g_olsSunDir" || n=="u_LightSource" || n=="g_hlGroundUp")return Rule::dir;
    if(n=="u_TextureMatrix")return Rule::texmat;
    if(n=="u_TexBaseAlpha")return Rule::scalar;
    return Rule::keep;
}
const ConstEntry* Table::find(Rule r) const {for(auto& e:entries)if(e.rule==r)return &e;return nullptr;}
const ConstEntry* Table::find(std::string_view n) const {for(auto& e:entries)if(e.name==n)return &e;return nullptr;}
Table parse_table(std::span<const std::byte> b) {
    Table t;
    try {
        const auto consts=be32(b,16);const auto cb=consts+4;const auto nc=be32(b,cb+12);const auto ci=cb+be32(b,cb+16);
        if(nc>4096)return {};
        for(uint32_t i=0;i<nc;++i) {
            const auto at=ci+i*20;const auto name_at=cb+be32(b,at);const auto meta=be32(b,at+4);const auto cnt=be32(b,at+8)>>16;
            std::string name;for(size_t k=name_at;k<b.size() && b[k]!=std::byte{0} && name.size()<128;++k)name.push_back(char(b[k]));
            if((meta>>16)!=2)continue;
            const uint32_t reg=meta&0xFFFF;if(reg>=256 || !cnt)continue;
            ConstEntry e{name,reg,std::min(cnt,256-reg),t.floats,rule_for(name)};t.floats+=4*e.count;t.entries.push_back(std::move(e));
        }
    } catch(const std::exception&) {return {};}
    return t;
}
void expand(const Table& t,const float* values,float* bank) {
    for(auto& e:t.entries)std::memcpy(bank+4*e.reg,values+e.off,16*size_t(e.count));
}

// ---------------------------------------------------------------- blending
namespace {
void apply_dir(float* reg4,const float* b4,double t,Counters* st) {
    if(std::equal(reg4,reg4+4,b4))return;
    const double la=std::sqrt(double(reg4[0])*reg4[0]+double(reg4[1])*reg4[1]+double(reg4[2])*reg4[2]);
    const double lb=std::sqrt(double(b4[0])*b4[0]+double(b4[1])*b4[1]+double(b4[2])*b4[2]);
    if(std::abs(la-1)<0.02 && std::abs(lb-1)<0.02) {
        double v[3];double n=0;for(int i=0;i<3;++i){v[i]=reg4[i]+t*(b4[i]-reg4[i]);n+=v[i]*v[i];}
        n=std::sqrt(n);if(n<1e-9)return;
        for(int i=0;i<3;++i)reg4[i]=float(v[i]/n);
        reg4[3]=float(reg4[3]+t*(b4[3]-reg4[3]));if(st)st->add("dir_nlerp");
    } else {for(int i=0;i<4;++i)reg4[i]=float(reg4[i]+t*(b4[i]-reg4[i]));if(st)st->add("dir_lerp");}
}
}
void blend_draw(const Table* vt,const Table* pt,const float* avs,const float* aps,const float* bvs,const float* bps,
    const FrameCtx& ctx,double t,uint32_t mask,float* ovs,float* ops,Counters* st) {
    const auto count=[&](const char* k,uint64_t n=1){if(st)st->add(k,n);};
    if(!vt){count("draw_no_vs_table");return;}
    if(mask&naive) {
        for(int bank=0;bank<2;++bank) {
            const Table* tb=bank?pt:vt;if(!tb)continue;
            float* o=bank?ops:ovs;const float* bb=bank?bps:bvs;
            for(auto& e:tb->entries)for(uint32_t i=4*e.reg;i<4*(e.reg+e.count);++i)o[i]=float(o[i]+t*(bb[i]-o[i]));
        }
        count("naive_draw");return;
    }
    std::optional<M4> mv_a,mv_b,mv_t;Res mv_res=Res::same;
    for(auto& e:vt->entries) {
        if(e.rule!=Rule::mv || e.count<3)continue;
        const auto rows=std::min(e.count,4u);const auto A=load(avs,e.reg,rows);const auto B=load(bvs,e.reg,rows);M4 out;
        mv_res=interp_affine(A,B,t,out);
        count(mv_res==Res::same?"mv_same":mv_res==Res::rigid?"mv_rigid":mv_res==Res::lerp?"mv_lerp_fallback":"mv_reject");
        mv_a=A;mv_b=B;mv_t=out;store(ovs,e.reg,rows,out);
    }
    std::vector<int> bone_choice;std::optional<Delta> bone_root;
    for(auto& e:vt->entries) {
        if(e.rule==Rule::normal && e.count>=3) {
            const auto A=load(avs,e.reg,3,3);const auto B=load(bvs,e.reg,3,3);M4 out;
            if(mv_res==Res::reject)continue;
            const auto res=interp_affine(A,B,t,out);if(res==Res::reject)continue;
            if(res==Res::lerp)count("normal_lerp_fallback");
            store(ovs,e.reg,3,out,3);
        } else if(e.rule==Rule::bones && e.count>=4) {
            if(mask&no_bones){count("bones_kept");continue;}
            const uint32_t n=e.count/4;
            std::vector<Delta> ds(n);std::vector<bool> ok(n,false);std::vector<M4> As(n),Bs(n);
            for(uint32_t k=0;k<n;++k) {
                As[k]=load(avs,e.reg+4*k,4);Bs[k]=load(bvs,e.reg+4*k,4);M4 ai;
                if(affine(As[k]) && affine(Bs[k]) && inv(As[k],ai)){ds[k]=decompose(mul(Bs[k],ai));ok[k]=ds[k].valid;}
            }
            int med=-1;double best=1e300;
            for(uint32_t i=0;i<n;++i){if(!ok[i])continue;double s=0;for(uint32_t j=0;j<n;++j)if(ok[j])s+=std::hypot(ds[i].tx-ds[j].tx,ds[i].ty-ds[j].ty,ds[i].tz-ds[j].tz);if(s<best){best=s;med=int(i);}}
            bone_choice.assign(n,2);
            if(med<0 || ds[med].rot.angle>limits.max_angle || tlen(ds[med])>limits.max_trans){count("bones_palette_kept",n);continue;}
            bone_root=ds[med];
            // Relative rule (S5B-P1): a bone is an outlier only when its own origin step is far beyond the palette's
            // median step (palette reorder / teleport) or its rotation departs from the body by > bone_angle. The V1
            // rule compared view-space delta translations against an absolute 0.35, which flagged ordinary limbs
            // whenever the camera dollied (lever arm about the view origin).
            std::vector<double> steps(n,0);double median=0;
            if(!(mask&bones_v1)) {
                std::vector<double> valid;
                for(uint32_t k=0;k<n;++k)if(ok[k]){steps[k]=std::hypot(Bs[k][0][3]-As[k][0][3],Bs[k][1][3]-As[k][1][3],Bs[k][2][3]-As[k][2][3]);valid.push_back(steps[k]);}
                if(!valid.empty()){std::nth_element(valid.begin(),valid.begin()+valid.size()/2,valid.end());median=valid[valid.size()/2];}
            }
            for(uint32_t k=0;k<n;++k) {
                if(!ok[k]){count("bone_not_rigid");continue;}
                bool outlier;
                if(mask&bones_v1)outlier=std::abs(ds[k].rot.angle-ds[med].rot.angle)>limits.bone_angle ||
                    std::hypot(ds[k].tx-ds[med].tx,ds[k].ty-ds[med].ty,ds[k].tz-ds[med].tz)>limits.bone_trans || ds[k].rot.angle>limits.max_angle;
                else outlier=std::abs(ds[k].rot.angle-ds[med].rot.angle)>limits.bone_angle || ds[k].rot.angle>limits.max_angle ||
                    steps[k]>limits.bone_step_factor*median+limits.bone_step_floor;
                bone_choice[k]=outlier?1:0;count(outlier?"bone_outlier_root":"bone_rigid");
                store(ovs,e.reg+4*k,4,mul(power(outlier?ds[med]:ds[k],t),As[k]));
            }
        }
    }
    for(auto& e:vt->entries) {
        if(e.rule!=Rule::bone_normals || e.count<3 || (mask&no_bones))continue;
        const uint32_t n=e.count/3;
        for(uint32_t k=0;k<n;++k) {
            const auto A=load(avs,e.reg+3*k,3,3);const auto B=load(bvs,e.reg+3*k,3,3);M4 out;
            const int choice=k<bone_choice.size()?bone_choice[k]:0;
            if(choice==2)continue;
            if(choice==1 && bone_root){store(ovs,e.reg+3*k,3,mul(rot_matrix(bone_root->rot,t),A),3);continue;}
            if(interp_affine(A,B,t,out)!=Res::reject)store(ovs,e.reg+3*k,3,out,3);
        }
    }
    for(auto& e:vt->entries) {
        if(e.rule!=Rule::proj || e.count<4)continue;
        const auto A=load(avs,e.reg,4);const auto B=load(bvs,e.reg,4);
        if(A==B){count("proj_same");continue;}
        if(mask&mvp_lerp){store(ovs,e.reg,4,lerp(A,B,t));count("proj_lerp_forced");continue;}
        if(mv_a && mv_b && mv_t) {
            if(mv_res==Res::reject){count("proj_reject");continue;}
            M4 ai,bi;if(inv(*mv_a,ai) && inv(*mv_b,bi)) {
                const auto pa=mul(A,ai),pb=mul(B,bi);
                store(ovs,e.reg,4,mul((mask&no_projection_blend)?pa:lerp(pa,pb,t),*mv_t));count("proj_draw_P");continue;
            }
        }
        if(ctx.pa_valid && ctx.pb_valid) {
            M4 pai,pbi;if(inv(ctx.pa,pai) && inv(ctx.pb,pbi)) {
                const auto XA=mul(pai,A),XB=mul(pbi,B);M4 out;Rot r1;
                if(affine(XA) && affine(XB) && rotation(XA,r1)) {
                    const auto res=interp_affine(XA,XB,t,out);
                    if(res==Res::reject){count("proj_reject");continue;}
                    if(res!=Res::lerp){store(ovs,e.reg,4,mul(lerp(ctx.pa,ctx.pb,t),out));count("proj_frame_P");continue;}
                }
            }
        }
        store(ovs,e.reg,4,lerp(A,B,t));count("proj_lerp_fallback");
    }
    for(int bank=0;bank<2;++bank) {
        const Table* tb=bank?pt:vt;if(!tb)continue;float* o=bank?ops:ovs;const float* bb=bank?bps:bvs;
        for(auto& e:tb->entries) {
            const uint32_t end=e.reg+e.count;
            if(e.rule==Rule::dir) {
                if(mask&no_dirs){count("dir_kept");continue;}
                for(uint32_t g=e.reg;g<end;++g)apply_dir(&o[4*g],bb+4*g,t,st);
            } else if(e.rule==Rule::texmat) {
                if(mask&no_texmat){count("texmat_kept");continue;}
                for(uint32_t i=4*e.reg;i<4*end;++i) {
                    double d=double(bb[i])-o[i];if(d==0)continue;
                    if(std::abs(d)>0.5){const double w=d-std::round(d);if(std::abs(w)<0.25){d=w;count("texmat_wrap");}else{count("texmat_jump_kept");continue;}}
                    o[i]=float(o[i]+t*d);
                }
            } else if(e.rule==Rule::scalar) {
                for(uint32_t i=4*e.reg;i<4*end;++i)o[i]=float(o[i]+t*(bb[i]-o[i]));
            }
        }
    }
}
void take_next_draw(const Table* vt,const FrameCtx& ctx,double t,float* ovs,Counters* st) {
    const auto count=[&](const char* k){if(st)st->add(k);};
    if(!vt || !ctx.camera.valid){count("take_next_plain");return;}
    M4 full_inv;if(!inv(power(ctx.camera,1),full_inv)){count("take_next_plain");return;}
    const M4 back=mul(power(ctx.camera,t),full_inv);     // camera of N+1 moved back to the blended viewpoint
    const M4 back_r=rot_matrix(ctx.camera.rot,t-1);
    std::optional<M4> mv_b,mv_t;
    for(auto& e:vt->entries) {
        if(e.rule!=Rule::mv || e.count<3)continue;
        const auto rows=std::min(e.count,4u);const auto B=load(ovs,e.reg,rows);if(!affine(B))continue;
        mv_b=B;mv_t=mul(back,B);store(ovs,e.reg,rows,*mv_t);count("take_next_mv");
    }
    for(auto& e:vt->entries) {
        if(e.rule==Rule::normal && e.count>=3 && mv_t)store(ovs,e.reg,3,mul(back_r,load(ovs,e.reg,3,3)),3);
        else if(e.rule==Rule::bones && e.count>=4)
            for(uint32_t k=0;k<e.count/4;++k){const auto B=load(ovs,e.reg+4*k,4);if(affine(B))store(ovs,e.reg+4*k,4,mul(back,B));}
        else if(e.rule==Rule::bone_normals && e.count>=3)
            for(uint32_t k=0;k<e.count/3;++k)store(ovs,e.reg+3*k,3,mul(back_r,load(ovs,e.reg+3*k,3,3)),3);
        else if(e.rule==Rule::dir)
            for(uint32_t g=e.reg;g<e.reg+e.count;++g) {
                float* r=&ovs[4*g];const double l=std::sqrt(double(r[0])*r[0]+double(r[1])*r[1]+double(r[2])*r[2]);if(std::abs(l-1)>0.02)continue;
                const double v[3]={r[0],r[1],r[2]};for(int i=0;i<3;++i)r[i]=float(back_r[i][0]*v[0]+back_r[i][1]*v[1]+back_r[i][2]*v[2]);
            }
    }
    const M4 pt=ctx.pa_valid && ctx.pb_valid?lerp(ctx.pa,ctx.pb,t):ctx.pb;
    for(auto& e:vt->entries) {
        if(e.rule!=Rule::proj || e.count<4)continue;
        const auto B=load(ovs,e.reg,4);
        if(affine(B)){count("take_next_ortho");continue;}    // HUD / screen-space: N+1 as is
        if(mv_b && mv_t) {
            M4 bi;if(!inv(*mv_b,bi))continue;auto P=mul(B,bi);
            if(ctx.pb_valid){double diff=0;for(int i=0;i<4;++i)for(int j=0;j<4;++j)diff=std::max(diff,std::abs(P[i][j]-ctx.pb[i][j]));if(diff<1e-3)P=pt;}
            store(ovs,e.reg,4,mul(P,*mv_t));count("take_next_proj_mv");continue;
        }
        if(!ctx.pb_valid)continue;
        M4 pbi;if(!inv(ctx.pb,pbi))continue;
        store(ovs,e.reg,4,mul(pt,mul(back,mul(pbi,B))));count("take_next_proj_frame");
    }
}

// ---------------------------------------------------------------- tracking
size_t KeyHash::operator()(const Key& k) const {
    uint64_t h=k.ib*0x9E3779B97F4A7C15ull;
    for(uint32_t v:{k.pc,k.lr,k.vs,k.ps,k.prim,k.count,k.up_draw})h=(h^v)*0x100000001B3ull+(h>>29);
    return size_t(h);
}
Key key(const DrawRec& d) {return {d.draw.site.pc,d.draw.site.lr,d.vs,d.ps,d.draw.primitive,d.draw.count,d.draw.up_draw,d.ib};}
std::vector<int> pair_draws(const Frame& a,const Frame& b) {
    std::unordered_map<Key,std::pair<std::vector<int>,size_t>,KeyHash> occ;occ.reserve(b.draws.size()*2);
    for(int j=0;j<int(b.draws.size());++j)occ[key(b.draws[j])].first.push_back(j);
    std::vector<int> r(a.draws.size(),-1);
    for(size_t i=0;i<a.draws.size();++i){auto it=occ.find(key(a.draws[i]));if(it==occ.end())continue;auto& [list,n]=it->second;if(n<list.size())r[i]=list[n];++n;}
    return r;
}
PairOptions pair_options_from_env() {
    PairOptions o;
    if(const char* v=std::getenv("CORE_LIVE_INTERP_PAIR"))o.position=std::string_view(v)!="0";
    if(const char* v=std::getenv("CORE_LIVE_INTERP_PAIR_MAX_JUMP"))o.max_jump=std::clamp(std::strtod(v,nullptr),0.0,4.0);
    if(const char* v=std::getenv("CORE_LIVE_INTERP_PAIR_EQUAL_RATIO"))o.equal_ratio=std::clamp(std::strtod(v,nullptr),0.0,1.0);
    return o;
}
namespace {
// Object-to-clip matrix of a draw: its MVP, or its MV through the frame projection.
bool clip_matrix(const Tracker& tr,const Frame& f,const DrawRec& d,M4& out) {
    const auto* t=tr.table(d.vs);if(!t || !d.tables)return false;
    const float* v=tr.values(f,d,false);
    if(const auto* p=t->find(Rule::proj);p && p->count>=4){out=load(v+p->off-4*p->reg,p->reg,4);return true;}
    if(const auto* mv=t->find(Rule::mv);mv && mv->count>=3 && f.projection_votes>0) {
        auto m=load(v+mv->off-4*mv->reg,mv->reg,std::min(mv->count,4u));if(mv->count<4)m[3]={0,0,0,1};
        out=mul(f.projection,m);return true;
    }
    return false;
}
// Registers are matrix rows (dp4 per row): the image of (x,y,z,1) is M*(x,y,z,1).
bool project(const M4& m,const double p[3],double& x,double& y) {
    double c[4];for(int i=0;i<4;++i)c[i]=m[i][0]*p[0]+m[i][1]*p[1]+m[i][2]*p[2]+m[i][3];
    if(!(c[3]>1e-4))return false;
    x=c[0]/c[3];y=c[1]/c[3];return std::isfinite(x) && std::isfinite(y);
}
// Origin plus the three unit-axis tips on screen. Draws that share an origin (segments rotated about one centre, as
// the menu ring's light trail) still differ by their axes. A tip behind the camera collapses onto the origin.
struct Pos {bool ok=false;double p[8]{};};
Pos draw_points(const Tracker& tr,const Frame& f,const DrawRec& d) {
    Pos r;M4 m;if(!clip_matrix(tr,f,d,m))return r;
    static constexpr double pts[4][3]={{0,0,0},{1,0,0},{0,1,0},{0,0,1}};
    if(!project(m,pts[0],r.p[0],r.p[1]))return r;
    r.ok=true;
    for(int k=1;k<4;++k)if(!project(m,pts[k],r.p[2*k],r.p[2*k+1])){r.p[2*k]=r.p[0];r.p[2*k+1]=r.p[1];}
    return r;
}
double origin_distance(const Pos& a,const Pos& b) {return std::hypot(a.p[0]-b.p[0],a.p[1]-b.p[1]);}
double shape_distance(const Pos& a,const Pos& b) {
    double d=origin_distance(a,b);
    for(int k=1;k<4;++k)d+=0.5*std::min(2.0,std::hypot(a.p[2*k]-b.p[2*k],a.p[2*k+1]-b.p[2*k+1]));
    return d;
}
}
bool draw_origin(const Tracker& tr,const Frame& f,const DrawRec& d,double& x,double& y) {
    const auto p=draw_points(tr,f,d);if(!p.ok)return false;x=p.p[0];y=p.p[1];return true;
}
std::vector<int> pair_draws(const Tracker& tr,const Frame& a,const Frame& b,const PairOptions& o,PairStats* stats) {
    auto r=pair_draws(a,b);
    PairStats local;auto& st=stats?*stats:local;st={};
    for(int x:r)if(x>=0)++st.paired;
    if(!o.position && o.max_jump<=0)return r;
    // Same-key groups with more than one candidate on either side are the ambiguous ones.
    std::unordered_map<Key,std::pair<std::vector<int>,std::vector<int>>,KeyHash> groups;groups.reserve(a.draws.size()*2);
    for(int i=0;i<int(a.draws.size());++i)groups[key(a.draws[i])].first.push_back(i);
    for(int j=0;j<int(b.draws.size());++j){auto it=groups.find(key(b.draws[j]));if(it!=groups.end())it->second.second.push_back(j);}
    std::vector<Pos> pa,pb;
    for(auto& [k,g]:groups) {
        auto& [ia,ib]=g;
        if(ib.empty() || (ia.size()<2 && ib.size()<2))continue;
        if(ia.size()==ib.size() && o.equal_ratio<=0 && o.max_jump<=0)continue; // order pairing stays: nothing to compute (tracking worker budget)
        pa.assign(ia.size(),{});pb.assign(ib.size(),{});
        for(size_t i=0;i<ia.size();++i)pa[i]=draw_points(tr,a,a.draws[size_t(ia[i])]);
        for(size_t j=0;j<ib.size();++j)pb[j]=draw_points(tr,b,b.draws[size_t(ib[j])]);
        if(o.position && ia.size()<=o.max_group && ib.size()<=o.max_group) {
            // Greedy global nearest matching between draws with a known origin; ties keep the occurrence order
            // (|rank difference|, then rank). Draws without an origin pair among themselves by order (last).
            struct Cand {double d;size_t skew,i,j;};std::vector<Cand> cands;cands.reserve(ia.size()*ib.size());
            for(size_t i=0;i<ia.size();++i)for(size_t j=0;j<ib.size();++j) {
                const bool both=pa[i].ok && pb[j].ok;if(!both && (pa[i].ok || pb[j].ok))continue;
                cands.push_back({both?shape_distance(pa[i],pb[j]):1e300,i>j?i-j:j-i,i,j});
            }
            std::sort(cands.begin(),cands.end(),[](const Cand& x,const Cand& y){return std::tie(x.d,x.skew,x.i,x.j)<std::tie(y.d,y.skew,y.i,y.j);});
            std::vector<char> used_a(ia.size(),0),used_b(ib.size(),0);size_t left=std::min(ia.size(),ib.size());
            std::vector<int> g(ia.size(),-1);double greedy_cost=0,order_cost=0;
            for(auto& c:cands) {
                if(!left)break;
                if(used_a[c.i] || used_b[c.j])continue;
                used_a[c.i]=used_b[c.j]=1;--left;g[c.i]=int(c.j);if(c.d<1e299)greedy_cost+=c.d;
            }
            for(size_t i=0;i<std::min(ia.size(),ib.size());++i)if(pa[i].ok && pb[i].ok)order_cost+=shape_distance(pa[i],pb[i]);
            // Equal counts: the order pairing is usually right (nothing appeared or disappeared; across a camera cut
            // the screen positions say nothing), so it is replaced only when it is clearly worse.
            if(ia.size()!=ib.size() || greedy_cost<o.equal_ratio*order_cost)
                for(size_t i=0;i<ia.size();++i) {
                    const int j=g[i]<0?-1:ib[size_t(g[i])];
                    if(r[size_t(ia[i])]!=j && j>=0)++st.reordered;
                    r[size_t(ia[i])]=j;
                }
        }
        if(o.max_jump>0) {
            std::unordered_map<int,size_t> rank_b;for(size_t j=0;j<ib.size();++j)rank_b[ib[j]]=j;
            for(size_t i=0;i<ia.size();++i) {
                const int j=r[size_t(ia[i])];if(j<0)continue;
                const auto& p=pa[i];const auto& q=pb[rank_b[j]];
                if(!p.ok || !q.ok || std::abs(p.p[0])>1.5 || std::abs(p.p[1])>1.5 || std::abs(q.p[0])>1.5 || std::abs(q.p[1])>1.5)continue; // off screen: no judgement
                if(origin_distance(p,q)>o.max_jump){r[size_t(ia[i])]=-1;++st.rejected;}
            }
        }
    }
    return r;
}
void Tracker::begin() {
    cur_=std::make_unique<Frame>();cur_->start=shadow_;cur_->start_dev=dev_;cur_->start_inputs=inputs_;
}
void Tracker::record(std::span<const capture::Command> commands,std::span<const std::byte> bytes) {
    Entry e;
    for(const auto& c:commands) {
        require(c.offset<=bytes.size() && c.length<=bytes.size()-c.offset,"interp payload range");
        const auto b=bytes.subspan(c.offset,c.length);bool keep=false;
        switch(c.type) {
        case capture::Op::device:
            if(c.address<=shadow_.size() && b.size()<=shadow_.size()-c.address) {
                if(dev_!=uint32_t(c.value)){shadow_={};dev_=uint32_t(c.value);}
                std::memcpy(shadow_.data()+c.address,b.data(),b.size());
            }
            keep=true;break;
        case capture::Op::raw: {
            const auto raw=pod<capture::payload::Raw>(b);size_t at=sizeof(raw);
            for(unsigned i=0;i<64;++i)if(raw.mask&(UINT64_C(1)<<(63-i))) {
                const uint64_t address=uint64_t(raw.address)+i*raw.unit;
                if(at+raw.unit<=b.size() && address>=dev_ && address+raw.unit<=uint64_t(dev_)+shadow_.size())
                    std::memcpy(shadow_.data()+(address-dev_),b.data()+at,raw.unit);
                at+=raw.unit;
            }
            keep=true;break;
        }
        case capture::Op::bytes:if(!c.value){inputs_[c.address].assign(b.begin(),b.end());keep=true;}break;
        case capture::Op::observer: {
            const auto ev=pod<capture::payload::Event>(b);
            if((ev.site.pc==0x824ED770 || ev.site.pc==0x824ED588) && ev.result && ev.shader_size==b.size()-sizeof(ev))
                tables_[ev.result]=parse_table(b.subspan(sizeof(ev)));
            break;
        }
        case capture::Op::draw:if(!light_)snapshot(pod<capture::payload::Draw>(b));inputs_.clear();keep=true;break;
        case capture::Op::resolve:case capture::Op::clear:inputs_.clear();keep=true;break;
        default:break; // physical writes, locks, observers, lifetimes, mapping, checks: never re-applied
        }
        if(keep && keep_stream_){auto k=c;k.offset=append(e.bytes,b);e.commands.push_back(k);}
    }
    if(!e.commands.empty())cur_->entries.push_back(std::move(e));
}
void Tracker::clear(const Clear& c) {
    if(!keep_stream_)return;
    Entry e;e.is_clear=true;e.clear={c.flags,c.color,c.stencil,c.native_targets,c.foreign_targets,c.depth,c.clip,{c.rectangles.begin(),c.rectangles.end()}};
    cur_->entries.push_back(std::move(e));
}
void Tracker::snapshot(const capture::payload::Draw& p) {
    auto& f=*cur_;DrawRec d;d.draw=p;d.dev=p.device;d.vs=be32(shadow_,vs_word);d.ps=be32(shadow_,ps_word);
    if(p.indexed) {
        const auto hp=be32(shadow_,index_word);
        if(auto i=inputs_.find(hp);i!=inputs_.end() && i->second.size()>=32) {
            const auto width=(be32(i->second,0)&0x80000000u)?4u:2u;
            d.ib=uint64_t(phys(be32(i->second,24)))+uint64_t(p.start)*width;
        }
    }
    const auto take=[&](const Table* t,uint32_t base,uint32_t& off) {
        off=uint32_t(f.pool.size());if(!t)return;
        f.pool.resize(f.pool.size()+t->floats);float* out=f.pool.data()+off;
        for(auto& e:t->entries) {
            const size_t at=base+16*size_t(e.reg),n=4*size_t(e.count);require(at+4*n<=shadow_.size(),"interp constant range");
            const auto* src=reinterpret_cast<const uint32_t*>(shadow_.data()+at);uint32_t* dst=reinterpret_cast<uint32_t*>(out+e.off);
            for(size_t i=0;i<n;++i)dst[i]=_byteswap_ulong(src[i]);
        }
    };
    const auto* vt=table(d.vs);const auto* pt=table(d.ps);
    take(vt,vs_base,d.vs_off);take(pt,ps_base,d.ps_off);d.tables=vt!=nullptr;
    if(keep_stream_ && d.next_candidate()) {
        Extra x;std::memcpy(x.fetch.data(),shadow_.data()+fetch_base,fetch_size);std::memcpy(x.index.data(),shadow_.data()+index_word,4);x.inputs=inputs_;
        d.extra=int32_t(f.extras.size());f.extras.push_back(std::move(x));
    }
    f.draws.push_back(d);
}
const Frame& Tracker::end_frame(uint64_t id) {
    auto& f=*cur_;f.id=id;
    if(!light_)std::tie(f.projection,f.projection_votes)=frame_projection(*this,f);
    auto& s=f.summary;s.resized=f.resized;s.p_valid=f.projection_votes>0;s.p11=f.projection[1][1];
    if(const auto* prev=latest();prev && !light_) {
        s.has_prev=true;PairStats ps;f.pair_from_prev=pair_draws(*this,*prev,f,pair_,&ps);
        s.pair_rate=prev->draws.empty()?0:double(ps.paired)/double(prev->draws.size());
        s.pair_rejected=ps.rejected;s.pair_reordered=ps.reordered;
        s.cam=camera_delta(*this,*prev,f,f.pair_from_prev);
        s.prev_p_valid=prev->summary.p_valid;s.prev_p11=prev->summary.p11;
    }
    history_.push_back(std::move(cur_));
    while(history_.size()>keep_)history_.pop_front();
    begin();
    return *history_.back();
}
const Frame* Tracker::get(uint64_t id) const {for(auto& f:history_)if(f->id==id)return f.get();return nullptr;}
const Frame* Tracker::before(const Frame& f) const {
    for(size_t i=1;i<history_.size();++i)if(history_[i].get()==&f)return history_[i-1].get();
    return nullptr;
}
void Tracker::restore(const std::array<std::byte,shadow_size>& shadow,uint32_t dev,const Inputs& inputs,Entry& out) {
    out={};out.commands.push_back({capture::Op::device,append(out.bytes,shadow),shadow_size,0,dev});
    for(auto& [address,b]:inputs)out.commands.push_back({capture::Op::bytes,append(out.bytes,b),uint32_t(b.size()),address,0});
}

namespace {
using QKey=std::array<long long,16>;
struct QHash {size_t operator()(const QKey& k) const {uint64_t h=0;for(auto v:k)h=(h^uint64_t(v))*0x100000001B3ull;return size_t(h);}};
template<class V> std::pair<M4,size_t> mode(const V& mats,double q) {
    std::unordered_map<QKey,std::pair<M4,size_t>,QHash> h;h.reserve(mats.size()*2);
    for(auto& m:mats){QKey k;for(int i=0;i<16;++i)k[i]=std::llround(m[i/4][i%4]/q);auto& e=h[k];if(!e.second)e.first=m;++e.second;}
    // Ties go to the smallest quantized key (the order the V1 validator's std::map produced).
    std::pair<M4,size_t> best{ident(),0};QKey best_key{};
    for(auto& [k,v]:h)if(v.second>best.second || (v.second==best.second && k<best_key)){best=v;best_key=k;}
    return best;
}
}
std::pair<M4,size_t> frame_projection(const Tracker& tr,const Frame& f) {
    std::vector<M4> ps;
    for(auto& d:f.draws) {
        const auto* t=tr.table(d.vs);if(!t || !d.tables)continue;
        const auto* mv=t->find("u_ModelViewMatrix");const auto* mvp=t->find("u_ModelViewProjectionMatrix");
        if(!mv || !mvp || mv->count<3 || mvp->count<4)continue;
        const float* v=tr.values(f,d,false);
        const auto m=load(v+mv->off-4*mv->reg,mv->reg,std::min(mv->count,4u));M4 mi;if(!affine(m) || !inv(m,mi))continue;
        ps.push_back(mul(load(v+mvp->off-4*mvp->reg,mvp->reg,4),mi));
    }
    return mode(ps,1e-4);
}
CameraStep camera_delta(const Tracker& tr,const Frame& a,const Frame& b,const std::vector<int>& pairs) {
    std::vector<M4> ds;
    for(size_t i=0;i<a.draws.size() && i<pairs.size();++i) {
        if(pairs[i]<0)continue;const auto& da=a.draws[i];const auto& db=b.draws[pairs[i]];
        const auto* t=tr.table(da.vs);if(!t || !da.tables || !db.tables)continue;
        const auto* mv=t->find("u_ModelViewMatrix");if(!mv || mv->count<3)continue;
        const auto rows=std::min(mv->count,4u);
        const auto ma=load(tr.values(a,da,false)+mv->off-4*mv->reg,mv->reg,rows),mb=load(tr.values(b,db,false)+mv->off-4*mv->reg,mv->reg,rows);
        M4 ai;if(!affine(ma) || !affine(mb) || !inv(ma,ai))continue;ds.push_back(mul(mb,ai));
    }
    auto [m,n]=mode(ds,1e-3);CameraStep c;c.d=decompose(m);c.votes=n;c.valid=n>0 && c.d.valid;return c;
}
FrameCtx context(const Tracker& tr,const Frame& a,const Frame& b,const std::vector<int>& pairs) {
    FrameCtx ctx;ctx.pa=a.projection;ctx.pa_valid=a.projection_votes>0;ctx.pb=b.projection;ctx.pb_valid=b.projection_votes>0;
    const auto c=(&pairs==&b.pair_from_prev && b.summary.has_prev)?b.summary.cam:camera_delta(tr,a,b,pairs);
    if(c.valid){ctx.camera=c.d;ctx.camera_n=c.votes;}
    return ctx;
}

// ---------------------------------------------------------------- re-submission
namespace {
struct Emit {
    Entry& e;std::vector<capture::Command> post;uint32_t dev;
    void runs(const Table* t,uint32_t base,const float* o,const float* a) {
        if(!t)return;
        for(auto& en:t->entries) {
            uint32_t r=en.reg;const uint32_t end=en.reg+en.count;
            while(r<end) {
                if(!std::memcmp(o+4*r,a+4*r,16)){++r;continue;}
                uint32_t q=r;while(q<end && std::memcmp(o+4*q,a+4*q,16))++q;
                const auto at=uint32_t(e.bytes.size());put_be(e.bytes,o+4*r,4*(q-r));
                e.commands.push_back({capture::Op::device,at,16*(q-r),base+16*r,dev});
                const auto back=uint32_t(e.bytes.size());put_be(e.bytes,a+4*r,4*(q-r));
                post.push_back({capture::Op::device,back,16*(q-r),base+16*r,dev});
                r=q;
            }
        }
    }
    template<size_t N> void raw(uint32_t address,const std::array<std::byte,N>& to,const std::array<std::byte,N>& from) {
        if(to==from)return;
        e.commands.push_back({capture::Op::device,append(e.bytes,to),uint32_t(N),address,dev});
        post.push_back({capture::Op::device,append(e.bytes,from),uint32_t(N),address,dev});
    }
};
}
namespace {
// Per-draw part of the plan: override writes (own payload), optional replacement draw, restore writes.
struct DrawPlan {Entry e;std::vector<capture::Command> post;capture::Command draw{};bool replaced=false,overridden=false;uint8_t state=0;};
void plan_draw(const Tracker& tr,const Frame& a,const Frame& b,const std::vector<int>& pairs,const FrameCtx& ctx,double t,uint32_t mask,
    size_t di,float* scratch,DrawPlan& p,Counters* st) {
    float *avs=scratch,*aps=avs+1024,*bvs=aps+1024,*bps=bvs+1024,*ovs=bps+1024,*ops=ovs+1024;
    const auto& A=a.draws[di];const int bi=di<pairs.size()?pairs[di]:-1;
    if(bi<0){p.state=1;if(st)st->add("draw_unpaired");return;}
    const auto& B=b.draws[size_t(bi)];
    const auto* vt=tr.table(A.vs);const auto* pt=tr.table(A.ps);
    if(!A.tables || !B.tables || !vt){p.state=2;if(st)st->add("draw_no_vs_table");return;}
    const bool take=!(mask&no_take_next) && A.next_candidate() && A.extra>=0 && B.extra>=0;
    expand(*vt,tr.values(a,A,false),avs);if(pt)expand(*pt,tr.values(a,A,true),aps);
    if(take) {
        expand(*vt,tr.values(b,B,false),ovs);if(pt)expand(*pt,tr.values(b,B,true),ops);
        take_next_draw(vt,ctx,t,ovs,st);
    } else {
        expand(*vt,tr.values(b,B,false),bvs);if(pt)expand(*pt,tr.values(b,B,true),bps);
        expand(*vt,tr.values(a,A,false),ovs);if(pt)expand(*pt,tr.values(a,A,true),ops);
        blend_draw(vt,pt,avs,aps,bvs,bps,ctx,t,mask,ovs,ops,st);
    }
    Emit em{p.e,{},A.dev};
    em.runs(vt,vs_base,ovs,avs);em.runs(pt,ps_base,ops,aps);
    if(take) {
        const auto& xa=a.extras[size_t(A.extra)];const auto& xb=b.extras[size_t(B.extra)];
        em.raw(fetch_base,xb.fetch,xa.fetch);em.raw(index_word,xb.index,xa.index);
        for(auto& [address,bytes]:xb.inputs)p.e.commands.push_back({capture::Op::bytes,append(p.e.bytes,bytes),uint32_t(bytes.size()),address,0});
        p.draw={capture::Op::draw,append(p.e.bytes,std::as_bytes(std::span(&B.draw,1))),uint32_t(sizeof(B.draw)),0,0};
        p.replaced=true;if(st)st->add("draw_taken_next");
    }
    p.overridden=!p.e.commands.empty() || take;p.post=std::move(em.post);
}
}
void build(const Tracker& tr,const Frame& a,const Frame& b,const std::vector<int>& pairs,const FrameCtx& ctx,double t,uint32_t mask,
    std::vector<Entry>& out,Counters* st,PlanStats* ps) {
    out.clear();out.emplace_back();Tracker::restore(a.start,a.start_dev,a.start_inputs,out.back());
    PlanStats local;auto& s=ps?*ps:local;
    // Per-draw plans are independent: compute them on up to 4 threads (single-threaded when counting rule stats).
    const size_t n=a.draws.size();std::vector<DrawPlan> plans(n);
    const size_t workers=st?1:std::clamp<size_t>(n/128,1,4);
    const auto work=[&](size_t first,size_t last) {
        std::vector<float> scratch(6*1024);
        for(size_t di=first;di<last;++di)plan_draw(tr,a,b,pairs,ctx,t,mask,di,scratch.data(),plans[di],st);
    };
    if(workers==1)work(0,n);
    else {
        std::vector<std::thread> threads;const size_t chunk=(n+workers-1)/workers;
        for(size_t w=1;w<workers;++w)threads.emplace_back(work,std::min(n,w*chunk),std::min(n,(w+1)*chunk));
        work(0,std::min(n,chunk));for(auto& th:threads)th.join();
    }
    size_t di=0;
    for(const auto& entry:a.entries) {
        if(entry.is_clear){out.push_back(entry);continue;}
        out.emplace_back();auto& e=out.back();e.bytes=entry.bytes;e.commands.reserve(entry.commands.size()+16);
        for(const auto& c:entry.commands) {
            if(c.type!=capture::Op::draw){e.commands.push_back(c);continue;}
            require(di<n,"interp draw count mismatch");
            auto& p=plans[di++];++s.draws;
            if(p.state==1)++s.unpaired;else if(p.state==2)++s.no_table;
            const auto base=uint32_t(e.bytes.size());e.bytes.insert(e.bytes.end(),p.e.bytes.begin(),p.e.bytes.end());
            for(auto k:p.e.commands){k.offset+=base;e.commands.push_back(k);}
            if(p.replaced){auto d=c;d.offset=p.draw.offset+base;d.length=p.draw.length;e.commands.push_back(d);++s.taken;}
            else e.commands.push_back(c);
            for(auto k:p.post){k.offset+=base;e.commands.push_back(k);}
            if(p.overridden)++s.overridden;
        }
    }
}
size_t patch_constants(const Tracker& tr,const Frame& a,const Frame& b,const std::vector<int>& pairs,const FrameCtx& ctx,double t,uint32_t mask,
    std::span<const ConstTarget> targets,unsigned workers) {
    mask=(mask|no_take_next)&~naive;
    const size_t n=std::min(a.draws.size(),targets.size());std::atomic<size_t> written{0};
    const auto work=[&](size_t first,size_t last) {
        std::vector<float> scratch(6*1024);float *avs=scratch.data(),*aps=avs+1024,*bvs=aps+1024,*bps=bvs+1024,*ovs=bps+1024,*ops=ovs+1024;
        size_t count=0;
        for(size_t di=first;di<last;++di) {
            const auto& target=targets[di];if(!target.vs)continue;
            const int bi=di<pairs.size()?pairs[di]:-1;if(bi<0)continue;
            const auto& A=a.draws[di];const auto& B=b.draws[size_t(bi)];
            const auto* vt=tr.table(A.vs);const auto* pt=tr.table(A.ps);
            if(!A.tables || !B.tables || !vt)continue;
            expand(*vt,tr.values(a,A,false),avs);expand(*vt,tr.values(b,B,false),bvs);expand(*vt,tr.values(a,A,false),ovs);
            if(pt){expand(*pt,tr.values(a,A,true),aps);expand(*pt,tr.values(b,B,true),bps);expand(*pt,tr.values(a,A,true),ops);}
            blend_draw(vt,pt,avs,aps,bvs,bps,ctx,t,mask,ovs,ops,nullptr);
            for(auto& e:vt->entries)if(e.rule!=Rule::keep)std::memcpy(target.vs+16*size_t(e.reg),ovs+4*e.reg,16*size_t(e.count));
            if(pt && target.ps)for(auto& e:pt->entries)if(e.rule!=Rule::keep)std::memcpy(target.ps+16*size_t(e.reg),ops+4*e.reg,16*size_t(e.count));
            ++count;
        }
        written+=count;
    };
    workers=unsigned(std::clamp<size_t>(std::min<size_t>(workers,n/128),1,8));
    if(workers==1)work(0,n);
    else {
        std::vector<std::thread> threads;const size_t chunk=(n+workers-1)/workers;
        for(size_t w=1;w<workers;++w)threads.emplace_back(work,std::min(n,w*chunk),std::min(n,(w+1)*chunk));
        work(0,std::min(n,chunk));for(auto& th:threads)th.join();
    }
    return written.load();
}

// ---------------------------------------------------------------- policy
const char* reason_name(Reason r) {
    static constexpr const char* names[]={"blend","no_previous","resized","pairing","camera_cut","camera_accel","fov_accel","not_racing"};
    return size_t(r)<std::size(names)?names[size_t(r)]:"?";
}
Reason decide_live(const Summary& a,const Summary& b,bool racing_a,bool racing_b,bool menus,bool fallback,bool paused,const Thresholds& th) {
    if(paused || (!menus && !(racing_a && racing_b)))return Reason::not_racing;
    return fallback?decide(a,b,th):(b.has_prev?Reason::blend:Reason::no_previous);
}
Reason decide(const Summary& a,const Summary& b,const Thresholds& th) {
    if(!b.has_prev)return Reason::no_previous;
    if(b.resized)return Reason::resized;
    if(b.pair_rate<th.min_pair_rate)return Reason::pairing;
    if(b.cam.valid && b.cam.votes>=th.min_votes && (b.cam.angle_deg()>th.max_cut_deg || tlen(b.cam.d)>th.max_cut_trans))return Reason::camera_cut;
    if(a.cam.valid && b.cam.valid && a.cam.votes>=th.min_votes && b.cam.votes>=th.min_votes) {
        const auto ra=rot_matrix(a.cam.d.rot,1),rb=rot_matrix(b.cam.d.rot,1);M4 rat=ident();
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)rat[i][j]=ra[j][i];
        Rot rel;if(rotation(mul(rb,rat),rel) && rel.angle*57.29577951308232>th.max_rot_accel_deg)return Reason::camera_accel;
        const double dt=std::hypot(b.cam.d.tx-a.cam.d.tx,b.cam.d.ty-a.cam.d.ty,b.cam.d.tz-a.cam.d.tz);
        if(dt>th.max_trans_accel+th.max_trans_accel_rel*std::max(tlen(a.cam.d),tlen(b.cam.d)))return Reason::camera_accel;
    }
    if(a.p_valid && b.p_valid && a.prev_p_valid && a.prev_p11!=0 && a.p11!=0) {
        const double r1=a.p11/a.prev_p11-1,r2=b.p11/a.p11-1;
        if(std::abs(r2-r1)>th.max_proj_accel)return Reason::fov_accel;
    }
    return Reason::blend;
}
}
