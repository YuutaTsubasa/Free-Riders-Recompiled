// SPDX-License-Identifier: GPL-3.0-or-later
#include "writer.h"
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstdio>
#include <numeric>

namespace core::capture {
namespace {
using namespace trace;
void need(bool b,const char* why){if(!b)throw std::runtime_error(why);}
Bytes scalars(std::span<const std::byte> source) {
    // Contract prefixes and numeric entries contain only aligned u32/u64 fields.
    // Encode 64-bit fields as low/high u32 limbs; raw ByteBlob tails are separate.
    static_assert(std::endian::native==std::endian::little);
    need(source.size()%4==0,"unaligned numeric capture payload");Bytes out(source.size());
    for(size_t i=0;i<source.size();i+=4){uint32_t limb;std::memcpy(&limb,source.data()+i,4);put(out,i,limb,4);}return out;
}
std::vector<size_t> references(const Bytes& p) {
    std::vector<size_t> refs;
    auto section=[&](size_t at,std::initializer_list<size_t> fields) {
        const auto start=u32(p,at),count=u32(p,at+4),stride=u32(p,at+8);
        for(size_t i=0;i<count;++i)for(auto f:fields)refs.push_back(start+i*stride+f);
    };
    switch(u32(p,8)) {
    case 1:break;
    case 2:refs={48,72};break;
    case 3:refs={32,48};break;
    case 4:refs={32,56,96};break; // Previous is reconstructed per resource below.
    case 5:refs={56,64,72};break;
    case 6:refs={40,48};break;
    case 7:refs={32,40,48};break;
    case 8:section(32,{8,16,24});break;
    case 9:section(32,{16,40});section(48,{24});break;
    case 10:refs={32,64};section(40,{8});break;
    case 11:refs={32};break;
    case 12:section(32,{8,16,24});break;
    case 13:section(32,{0});break;
    case 14:refs={32,40,176,200,224,240};break;
    case 15:break;
    case 16:refs={32,96,120};break;
    case 17:refs={32,72};break;
    case 18:refs={32,40,48,56,64,168,184};break;
    case 19:break;
    case 20:refs={32,40,72};break;
    case 21:refs={32,56};break;
    default:throw std::runtime_error("unknown capture definition");
    }
    return refs;
}
uint64_t number(const char* name,uint64_t fallback) {
    auto value=std::getenv(name);if(!value)return fallback;
    char* end=nullptr;auto n=std::strtoull(value,&end,10);need(*value && !*end && *value!='-' && n>0,"invalid diagnostic trace window");return n;
}
}
Writer::Writer(trace::Bytes header,uint64_t first,uint64_t frames,uint64_t budget)
    :header_(std::move(header)),first_(first),limit_(frames),budget_(budget) {
    need(header_.size()==256 && first && frames && first<=UINT64_MAX-frames,"invalid trace header/window");
    trace::put(header_,20,c::block_schema,4);
}
std::unique_ptr<Writer> Writer::from_environment() {
    const char* output=std::getenv("CORE_S2_TRACE");if(!output)return {};
    const char* header=std::getenv("CORE_S2_TRACE_HEADER");need(header!=nullptr,"CORE_S2_TRACE_HEADER is required");
    std::ifstream input(header,std::ios::binary);trace::Bytes bytes(256);
    need(bool(input.read(reinterpret_cast<char*>(bytes.data()),256)) && input.peek()==EOF,"invalid diagnostic header file");
    auto writer=std::make_unique<Writer>(std::move(bytes),number("CORE_S2_TRACE_FIRST",1),number("CORE_S2_TRACE_FRAMES",1));
    writer->output_=output;need(!std::filesystem::exists(writer->output_),"diagnostic trace output already exists");return writer;
}
void Writer::append(uint32_t kind,uint64_t frame,uint64_t sequence,trace::Bytes payload) {
    using namespace trace;
    need(body_.size()+48+payload.size()<=budget_,"diagnostic trace exceeds bounded byte budget");
    Bytes record(48);put(record,0,kind,4);put(record,8,payload.size());put(record,16,frame);put(record,24,sequence);put(record,32,++ordinal_);
    Bytes digest(record.begin(),record.begin()+40);digest.insert(digest.end(),payload.begin(),payload.end());put(record,40,hash(digest));
    record.insert(record.end(),payload.begin(),payload.end());body_.insert(body_.end(),record.begin(),record.end());
    if(frame && kind!=3)frame_bytes_.insert(frame_bytes_.end(),record.begin(),record.end());
}
void Writer::definitions(std::span<const BlockPtr> roots,uint64_t native_sequence) {
    using namespace trace;
    std::map<uint64_t,BlockPtr> definitions;std::vector<BlockPtr> work(roots.begin(),roots.end());
    while(!work.empty()) {
        auto p=work.back();work.pop_back();if(!p || ids_.contains(p->header().id) || definitions.contains(p->header().id))continue;
        definitions.emplace(p->header().id,p);work.insert(work.end(),p->dependencies.begin(),p->dependencies.end());
    }
    for(auto [native_id,block]:definitions) {
        auto h=block->header();Bytes p;
        if(h.kind==c::BlockKind::byte_blob) {
            std::vector<std::byte> contiguous;
            if(h.byte_length!=block->bytes.size())contiguous=materialize(block);
            const auto owned=contiguous.empty()?std::span<const std::byte>(block->bytes):std::span<const std::byte>(contiguous);
            p=scalars(owned.first(sizeof(c::ByteBlob)));auto raw=owned.subspan(sizeof(c::ByteBlob));
            p.insert(p.end(),reinterpret_cast<const uint8_t*>(raw.data()),reinterpret_cast<const uint8_t*>(raw.data()+raw.size()));
            put(p,32,hash(std::span(p).subspan(sizeof(c::ByteBlob))));
        }else p=scalars(block->bytes);
        ids_[native_id]=++next_id_;put(p,0,next_id_);
        for(auto at:references(p))if(auto native=u64(p,at)) {
            need(ids_.contains(native),"trace lease omitted a definition dependency");put(p,at,ids_.at(native));
        }
        if(h.kind==c::BlockKind::resource_version) {
            const auto resource=u64(p,32);put(p,40,++versions_[resource]);put(p,48,latest_[resource]);latest_[resource]=next_id_;
            if(auto producer=u64(p,80)) {
                if(producer==native_sequence)put(p,80,sequence_);
                // shortcut: pre-window GPU contents need a real readback/history backend before replay.
                else {put(p,80,0);put(p,88,5,4);put(p,56,0);}
            }
        }
        if(h.kind==c::BlockKind::frame_info)
            for(size_t at=u32(p,120),end=at+u32(p,132);at<end;at+=32) {
                const auto cutoff=u64(p,at+24);put(p,at+24,cutoff<native_first_sequence_?0:cutoff-native_first_sequence_+1);
            }
        if(h.kind==c::BlockKind::byte_blob)snapshot_+=u32(p,44);
        append(1,frame_,0,std::move(p));++frame_defs_;++defs_;
    }
}
void Writer::packet(const c::RingSlot& packet,std::span<const BlockPtr> roots) {
    using namespace trace;
    const auto native=packet.draw.header;
    if(done_ || native.logical_frame_id<first_)return;
    need(native.logical_frame_id==first_+frame_-1,"diagnostic window frame order");
    if(!native_first_sequence_)native_first_sequence_=native.sequence;
    ++sequence_;if(!first_sequence_)first_sequence_=sequence_;
    definitions(roots,native.sequence);
    auto p=scalars(std::as_bytes(std::span(&packet,1)));put(p,0,frame_);put(p,8,sequence_);
    std::vector<size_t> refs;
    switch(native.kind) {
    case c::PacketKind::draw:refs={32,40,48,56,64,72,112};put(p,120,sequence_);break;
    case c::PacketKind::clear:refs={32,40,48};put(p,56,sequence_);break;
    case c::PacketKind::resolve:refs={32,48};need(!u64(p,40),"trace writer needs completion records for Resolve ticket");put(p,56,sequence_);break;
    case c::PacketKind::end_frame:refs={32,40,48};put(p,56,sequence_);break;
    case c::PacketKind::upload:refs={32,40,48};put(p,56,sequence_);break;
    case c::PacketKind::readback:throw std::runtime_error("trace writer cannot omit readback completion records");
    case c::PacketKind::release:refs={32};put(p,48,sequence_-1);put(p,56,sequence_);break;
    default:throw std::runtime_error("unknown capture packet");
    }
    for(auto at:refs)if(auto native_id=u64(p,at)){need(ids_.contains(native_id),"trace packet missing leased definition");put(p,at,ids_.at(native_id));}
    ++counts_[uint32_t(native.kind)];++packets_;append(2,frame_,sequence_,std::move(p));
    if(native.kind==c::PacketKind::end_frame) {
        close_frame();
        if(frames_==limit_) {
            auto encoded=finish();
            if(!output_.empty()) {
                FILE* file=nullptr;need(fopen_s(&file,output_.string().c_str(),"wbx")==0 && file,"cannot exclusively create trace output");
                auto incomplete=header_;put(incomplete,24,0,4);put(incomplete,232,0);put(incomplete,248,hash(std::span(incomplete).first(248)));
                const bool written=std::fwrite(incomplete.data(),1,incomplete.size(),file)==incomplete.size() &&
                    std::fwrite(encoded.data()+256,1,encoded.size()-256,file)==encoded.size()-256 && std::fflush(file)==0 &&
                    std::fseek(file,0,SEEK_SET)==0 && std::fwrite(encoded.data(),1,256,file)==256 && std::fflush(file)==0;
                const bool closed=std::fclose(file)==0;
                need(written && closed,"diagnostic trace write failed");
                std::fprintf(stderr,"S2_TRACE complete path=%s first=%llu frames=%llu bytes=%zu\n",output_.string().c_str(),first_,frames_,encoded.size());
            }
        }
    }
}
void Writer::close_frame() {
    using namespace trace;Bytes p(112);put(p,0,frame_);put(p,8,first_sequence_);put(p,16,sequence_);
    put(p,24,std::accumulate(std::begin(counts_),std::end(counts_),uint64_t(0)));put(p,32,frame_defs_);put(p,40,snapshot_);
    for(auto [kind,at]:{std::pair{1u,48u},{2u,56u},{3u,64u},{5u,72u},{6u,80u},{7u,88u}})put(p,at,counts_[kind]);
    put(p,96,hash(frame_bytes_));put(p,104,1,4);append(3,frame_,sequence_,std::move(p));
    frame_bytes_.clear();std::fill(std::begin(counts_),std::end(counts_),0);first_sequence_=frame_defs_=snapshot_=0;++frame_;++frames_;
}
trace::Bytes Writer::finish() {
    using namespace trace;
    need(frames_ && !first_sequence_,"trace window has no complete frames");
    if(!done_) {
        Bytes footer(48);put(footer,0,ordinal_+1);put(footer,8,frames_);put(footer,16,packets_);put(footer,24,defs_);put(footer,32,hash(body_));put(footer,40,1,4);append(6,0,0,std::move(footer));
        put(header_,232,ordinal_);put(header_,248,hash(std::span(header_).first(248)));done_=true;
    }
    auto out=header_;out.insert(out.end(),body_.begin(),body_.end());
    decode(out); // One shared wire validator; unverified capture is still inspectable.
    return out;
}
}
