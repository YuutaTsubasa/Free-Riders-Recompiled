// SPDX-License-Identifier: GPL-3.0-or-later
// Console layouts/dispositions follow the upstream save contract; host IO is transactional.
#include "content_files.h"
#include "guest_services.h"
#include "runtime.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>

namespace core {
namespace fs=std::filesystem;
namespace {
constexpr uint32_t invalid=0xc000000d,denied=0xc0000022,bad_handle=0xc0000008,missing=0xc0000034;
void check(uint32_t address,uint32_t length) {
    if (!address || !guest_thread->memory->is_committed(address,length)) throw std::runtime_error("invalid content guest buffer");
}
bool overlap(uint32_t a,uint32_t an,uint32_t b,uint32_t bn) {
    return an && bn && uint64_t(a)<uint64_t(b)+bn && uint64_t(b)<uint64_t(a)+an;
}
void io_status(uint32_t io,uint32_t status,uint32_t bytes=0) {
    if (io) { store(io,status,4); store(io+4,bytes,4); }
}
std::string lower(std::string s) { for (auto& c:s) if (c>='A' && c<='Z') c+='a'-'A'; return s; }
bool component(const std::string& s) {
    if (s.empty() || s=="." || s==".." || s.back()=='.' || s.back()==' ' ||
        s.find_first_of("\\/:*?<>\"|")!=std::string::npos ||
        std::any_of(s.begin(),s.end(),[](unsigned char c){return c<32 || c>=127;})) return false;
    const auto stem=lower(s.substr(0,s.find('.')));
    return stem!="con" && stem!="prn" && stem!="aux" && stem!="nul" &&
        !(stem.size()==4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3]>='1' && stem[3]<='9');
}
bool below(const fs::path& path,const fs::path& root) {
    const auto p=lower(path.generic_string()); auto r=lower(root.generic_string());
    if (!r.empty() && r.back()=='/') r.pop_back();
    return p==r || (p.size()>r.size() && p.starts_with(r) && p[r.size()]=='/');
}
// Reject junctions/symlinks as well as lexical traversal before any destructive operation.
bool safe_path(const fs::path& path,const fs::path& root) {
    if (!below(path.lexically_normal(),root)) return false;
    auto current=path;
    for (;;) {
        const auto attributes=GetFileAttributesW(current.c_str());
        if (attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        if (current==root) return true;
        const auto parent=current.parent_path(); if (parent==current || current.empty()) return false;
        current=parent;
    }
}
std::string text(uint32_t address,uint32_t capacity) {
    std::string result;
    for (uint32_t i=0;i<capacity;++i) {
        if (uint64_t(address)+i>=GuestMemory::size) throw std::runtime_error("content string wraps");
        check(address+i,1); const char c=char(load(address+i,1));
        if (!c) return result; result+=c;
    }
    throw std::runtime_error("unterminated content string");
}
uint32_t native_error(DWORD error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND: return missing;
    case ERROR_PATH_NOT_FOUND: return 0xc000003a;
    case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return 0xc0000035;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return 0xc0000043;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return 0xc000007f;
    case ERROR_INVALID_PARAMETER: case ERROR_NEGATIVE_SEEK: return invalid;
    case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: return denied;
    case ERROR_DIR_NOT_EMPTY: return 0xc0000101;
    default: return 0xc0000185; // Preserve failure instead of acknowledging a lost write.
    }
}
uint32_t information(HANDLE native,uint32_t output,uint32_t kind,uint64_t position,bool deleting) {
    FILE_BASIC_INFO basic{}; FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandleEx(native,FileBasicInfo,&basic,sizeof(basic)) ||
        !GetFileInformationByHandleEx(native,FileStandardInfo,&standard,sizeof(standard))) return native_error(GetLastError());
    if (kind==14) { store(output,position,8); return 0; }
    if (kind==27) { store(output,0,4); return invalid; }
    if (kind==4 || kind==34) {
        store(output,uint64_t(basic.CreationTime.QuadPart),8); store(output+8,uint64_t(basic.LastAccessTime.QuadPart),8);
        store(output+16,uint64_t(basic.LastWriteTime.QuadPart),8); store(output+24,uint64_t(basic.ChangeTime.QuadPart),8);
    }
    if (kind==4) { store(output+32,basic.FileAttributes,4); store(output+36,0,4); }
    else if (kind==5) {
        store(output,uint64_t(standard.AllocationSize.QuadPart),8); store(output+8,uint64_t(standard.EndOfFile.QuadPart),8);
        store(output+16,standard.NumberOfLinks,4); store(output+20,deleting,1);
        store(output+21,standard.Directory,1); store(output+22,0,2);
    } else if (kind==34) {
        store(output+32,uint64_t(standard.AllocationSize.QuadPart),8); store(output+40,uint64_t(standard.EndOfFile.QuadPart),8);
        store(output+48,basic.FileAttributes,4); store(output+52,0,4);
    }
    return 0;
}
std::array<uint8_t,0x50> device_record(const fs::path& root) {
    std::error_code error; fs::create_directories(root,error);
    if (error) throw std::runtime_error("cannot create save directory: "+error.message());
    const auto space=fs::space(root,error);
    if (error) throw std::runtime_error("cannot query save device: "+error.message());
    std::array<uint8_t,0x50> record{};
    const auto put=[&](unsigned at,uint64_t value,unsigned width) { for (unsigned i=0;i<width;++i) record[at+i]=uint8_t(value>>((width-1-i)*8)); };
    const auto total=std::min<uint64_t>(space.capacity,250ull<<30);
    put(0,1,4); put(4,1,4); put(8,total,8); put(16,std::min<uint64_t>(space.available,total),8);
    const char* name="Hard Drive"; for (unsigned i=0;name[i];++i) put(24+i*2,name[i],2);
    return record;
}
}
struct ContentFiles::File {
    fs::path path,temp;
    HANDLE native=INVALID_HANDLE_VALUE;
    uint64_t position=0;
    uint32_t access=0,share=0;
    uint32_t failure=0;
    bool directory=false,writable=false,deleting=false,dirty=false;
    ~File() {
        if (native!=INVALID_HANDLE_VALUE) CloseHandle(native);
        if (!temp.empty()) DeleteFileW(temp.c_str());
    }
};
ContentFiles::ContentFiles(GuestMemory& memory,fs::path root):memory_(memory),root_(fs::absolute(root).lexically_normal()) {
    if (root_.filename().empty() && root_!=root_.root_path()) root_=root_.parent_path();
}
ContentFiles::~ContentFiles() = default;
std::string ContentFiles::root_name(uint32_t address) {
    auto name=lower(text(address,16));
    if (!name.empty() && name.back()==':') name.pop_back();
    if (!component(name) || name=="game") throw std::runtime_error("invalid content mount name");
    return name;
}
fs::path ContentFiles::package_path(uint64_t owner,uint32_t type,const std::string& name) {
    char xuid[17],kind[9]; std::snprintf(xuid,sizeof(xuid),"%016llX",owner); std::snprintf(kind,sizeof(kind),"%08X",type);
    return root_/xuid/kind/name;
}
bool ContentFiles::claims(std::string path) {
    if (path.starts_with("\\??\\")) path.erase(0,4);
    const auto colon=path.find(':');
    std::lock_guard lock(mutex_);
    return colon!=std::string::npos && mounts_.contains(lower(path.substr(0,colon)));
}
fs::path ContentFiles::resolve_locked(std::string path) {
    if (path.starts_with("\\??\\")) path.erase(0,4);
    const auto colon=path.find(':'); if (colon==std::string::npos) return {};
    const auto mount=mounts_.find(lower(path.substr(0,colon))); if (mount==mounts_.end()) return {};
    auto result=mount->second;
    size_t begin=colon+1;
    while (begin<path.size() && (path[begin]=='\\' || path[begin]=='/')) ++begin;
    while (begin<path.size()) {
        const auto end=path.find_first_of("\\/",begin);
        const auto part=path.substr(begin,end==std::string::npos ? end : end-begin);
        if (!component(part)) return {};
        result/=part;
        if (end==std::string::npos) break;
        begin=end+1; if (begin==path.size()) return {};
    }
    return safe_path(result,root_) ? result : fs::path{};
}
fs::path ContentFiles::resolve(std::string path) { std::lock_guard lock(mutex_); return resolve_locked(std::move(path)); }
uint32_t ContentFiles::create(uint64_t owner,uint32_t root,uint32_t data,uint32_t flags,uint32_t disposition,uint32_t license) {
    const auto name=root_name(root);
    check(data,0x134); if (disposition) check(disposition,4); if (license) check(license,4);
    const auto device=uint32_t(load(data,4)),type=uint32_t(load(data+4,4)),mode=flags&15;
    const auto filename=text(data+0x108,42);
    if (!component(filename) || mode<1 || mode>5) return 87;
    if (device>1) return 3;
    const auto directory=package_path(owner,type,filename);
    std::lock_guard lock(mutex_);
    if (!safe_path(directory,root_)) return 5;
    if (mounts_.contains(name)) return 183;
    std::error_code error;
    const bool exists=fs::is_directory(directory,error);
    if (error && error!=std::errc::no_such_file_or_directory) return 5;
    std::fprintf(stderr,"CONTENT package path=%s exists=%u mode=%u\n",directory.string().c_str(),unsigned(exists),mode);
    if (mode==1 && exists) return 183;
    if ((mode==3 || mode==5) && !exists) return 2;
    const bool created=!exists || mode==2 || mode==5;
    if (exists && created) {
        for (const auto& [handle,file]:files_) if (below(file->path,directory)) return 32;
        for (const auto& [mounted,path]:mounts_) if (path==directory) return 32;
        fs::remove_all(directory,error); if (error) return 5;
    }
    fs::create_directories(directory,error); if (error) return 5;
    if (created) {
        const fs::path sidecar=fs::path(directory).concat(L".name");
        if (!safe_path(sidecar,root_)) return 5;
        std::vector<uint8_t> display;
        for (unsigned i=0;i<128;++i) {
            const auto c=uint16_t(load(data+8+i*2,2)); if (!c) break;
            display.push_back(uint8_t(c)); display.push_back(uint8_t(c>>8));
        }
        File name_file; name_file.path=sidecar;
        if (stage(name_file,true)) return 5;
        DWORD written=0;
        if (!WriteFile(name_file.native,display.data(),DWORD(display.size()),&written,nullptr) || written!=display.size()) return 5;
        if (commit(name_file)) return 5;
    }
    mounts_.emplace(name,directory);
    if (disposition) store(disposition,created ? 1 : 2,4); if (license) store(license,0,4);
    std::fprintf(stderr,"CONTENT create root=%s path=%s mode=%u disposition=%u\n",name.c_str(),directory.string().c_str(),mode,created ? 1 : 2);
    return 0;
}
uint32_t ContentFiles::unmount(uint32_t root) {
    const auto name=root_name(root); std::lock_guard lock(mutex_);
    const auto found=mounts_.find(name); if (found==mounts_.end()) return 2;
    // Existing handles retain their package after unmount; publish their completed writes first.
    for (auto& [handle,file]:files_) if (below(file->path,found->second)) { const auto status=commit(*file); if (status) return 5; }
    std::fprintf(stderr,"CONTENT close root=%s path=%s\n",name.c_str(),found->second.string().c_str());
    mounts_.erase(found); return 0;
}
uint32_t ContentFiles::creator(uint64_t owner,uint32_t data,uint32_t output,uint32_t xuid) {
    check(data,0x134); if (output) check(output,4); if (xuid) check(xuid,8);
    if (output) store(output,1,4); if (xuid) store(xuid,owner,8); return 0;
}
uint32_t ContentFiles::device_data(uint32_t device,uint32_t output) {
    if (device!=1) return 2; check(output,0x50);
    if (!safe_path(root_,root_)) return 5;
    const auto record=device_record(root_); memory_.write(output,record.data(),record.size());
    return 0;
}
uint32_t ContentFiles::create_enumerator(uint64_t owner,uint32_t device,uint32_t type,uint32_t flags,uint32_t count,uint32_t size,uint32_t output) {
    if (device>1) return 2;
    // shortcut: enumerators support zero flags; add content filters when a title requests them.
    if (!count || count>UINT32_MAX/0x134 || flags) return 87;
    check(size,4); check(output,4);
    Enumeration enumeration{0x134,count};
    std::lock_guard lock(mutex_);
    const auto directory=package_path(owner,type,""); if (!safe_path(directory,root_)) return 5;
    std::error_code error; std::vector<fs::path> paths;
    for (fs::directory_iterator it(directory,error),end;!error && it!=end;it.increment(error)) {
        if (!safe_path(it->path(),root_)) continue;
        if (it->is_directory(error) && component(it->path().filename().string()) && it->path().filename().string().size()<42) paths.push_back(it->path());
    }
    if (error && error!=std::errc::no_such_file_or_directory) return 5;
    std::sort(paths.begin(),paths.end());
    for (const auto& path:paths) {
        const auto start=enumeration.records.size(); enumeration.records.resize(start+0x134);
        auto* record=enumeration.records.data()+start; record[3]=1;
        const auto be=__builtin_bswap32(type); std::memcpy(record+4,&be,4);
        const auto filename=path.filename().string(); std::memcpy(record+0x108,filename.data(),filename.size());
        const auto sidecar=fs::path(path).concat(L".name");
        if (safe_path(sidecar,root_)) {
            std::ifstream in(sidecar,std::ios::binary);
            for (unsigned i=0;i<128;++i) { const int low=in.get(),high=in.get(); if (low<0 || high<0) break; record[8+i*2]=uint8_t(high); record[9+i*2]=uint8_t(low); }
        }
    }
    if (next_enumerator_>=0x72500000) return 8;
    store(size,count*0x134,4); store(output,next_enumerator_,4);
    enumerators_.emplace(next_enumerator_,std::move(enumeration)); next_enumerator_+=4; return 0;
}
uint32_t ContentFiles::create_device_enumerator(uint32_t,uint32_t flags,uint32_t count,uint32_t size,uint32_t output) {
    if (flags || !count || count>UINT32_MAX/0x50) return 87;
    check(size,4); check(output,4);
    std::lock_guard lock(mutex_);
    if (!safe_path(root_,root_)) return 5;
    if (next_enumerator_>=0x72500000) return 8;
    const auto record=device_record(root_);
    Enumeration e{0x50,count,0,{record.begin(),record.end()}};
    store(size,count*0x50,4); store(output,next_enumerator_,4);
    enumerators_.emplace(next_enumerator_,std::move(e)); next_enumerator_+=4; return 0;
}
uint32_t ContentFiles::enumerate(uint32_t handle,uint32_t buffer,uint32_t bytes,uint32_t count,uint32_t& transferred) {
    if (count) check(count,4); if (bytes) check(buffer,bytes);
    if (overlap(buffer,bytes,count,count ? 4 : 0)) throw std::runtime_error("overlapping enumeration outputs");
    const auto pin=memory_.pin_file_outputs(buffer,bytes,0);
    std::lock_guard lock(mutex_); const auto it=enumerators_.find(handle); if (it==enumerators_.end()) return 6;
    auto& e=it->second;
    if (bytes<e.stride) return 122;
    const auto available=(e.records.size()-e.position)/e.stride;
    transferred=uint32_t(std::min<size_t>({available,e.limit,bytes/e.stride}));
    if (transferred) memory_.write(buffer,e.records.data()+e.position,transferred*e.stride);
    e.position+=transferred*e.stride;
    if (count) store(count,transferred,4);
    return transferred ? 0 : 18;
}
uint32_t ContentFiles::stage(File& file,bool truncate) {
    if (!file.temp.empty()) return 0;
    if (!safe_path(file.path,root_)) return denied;
    // shortcut: staging uses MAX_PATH temp names; use long-path temp creation if save roots exceed that limit.
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(file.path.parent_path().c_str(),L"sfr",0,temporary)) return native_error(GetLastError());
    const fs::path staged=temporary;
    if (!truncate && file.native!=INVALID_HANDLE_VALUE && !CopyFileW(file.path.c_str(),staged.c_str(),FALSE)) {
        const auto status=native_error(GetLastError()); DeleteFileW(staged.c_str()); return status;
    }
    const auto native=CreateFileW(staged.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (native==INVALID_HANDLE_VALUE) { const auto status=native_error(GetLastError()); DeleteFileW(staged.c_str()); return status; }
    // Windows replacement needs the destination closed, even when it shared delete access.
    if (file.native!=INVALID_HANDLE_VALUE) CloseHandle(file.native);
    file.temp=staged; file.native=native; file.dirty=truncate; return 0;
}
uint32_t ContentFiles::commit(File& file) {
    if (file.deleting) return 0;
    if (file.failure) return file.failure;
    if (!file.dirty || file.directory) return 0;
    if (!safe_path(file.path,root_) || !safe_path(file.temp,root_)) return denied;
    if (!FlushFileBuffers(file.native)) return native_error(GetLastError());
    if (!MoveFileExW(file.temp.c_str(),file.path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return native_error(GetLastError());
    file.temp.clear(); file.dirty=false;
    return 0;
}
void ContentFiles::open(PPCContext& ctx,const std::string& path,uint32_t options) {
    const uint32_t output=ctx.r3.u32,io=ctx.r6.u32,disposition=ctx.r10.u32,access=ctx.r4.u32,share=ctx.r9.u32;
    check(output,4); check(io,8);
    if (overlap(output,4,io,8)) throw std::runtime_error("overlapping content open outputs");
    auto pin=memory_.pin_file_outputs(output,4,io);
    std::lock_guard lock(mutex_);
    const auto host=resolve_locked(path);
    uint32_t status=0,handle=0xffffffff,created=1;
    if (host.empty()) status=denied;
    else if (disposition>5 || share>7 || (options&~0x00ffffffu) || ((options&1) && (options&0x40))) status=invalid;
    auto file=std::make_unique<File>(); file->path=host; file->access=access; file->share=share;
    file->writable=(access&(GENERIC_WRITE|GENERIC_ALL|FILE_WRITE_DATA|FILE_APPEND_DATA))!=0;
    file->deleting=(options&0x1000)!=0;
    if (!status && (file->deleting || disposition==0) && !(access&(DELETE|GENERIC_ALL))) status=denied;
    const bool truncating=disposition==0 || disposition==4 || disposition==5;
    if (!status && truncating && !file->writable) status=denied;
    DWORD attributes=INVALID_FILE_ATTRIBUTES;
    if (!status) attributes=GetFileAttributesW(host.c_str());
    const bool exists=attributes!=INVALID_FILE_ATTRIBUTES;
    if (!status && !exists && (disposition==1 || disposition==4)) status=missing;
    if (!status && exists && disposition==2) status=0xc0000035;
    file->directory=exists ? (attributes&FILE_ATTRIBUTE_DIRECTORY)!=0 : (options&1)!=0;
    if (!status && exists && ((options&1) && !file->directory)) status=0xc0000103;
    if (!status && file->directory && (options&0x40)) status=0xc00000ba;
    if (!status && file->directory && truncating) status=invalid;
    if (!status && !exists && !fs::is_directory(host.parent_path())) status=0xc000003a;
    // shortcut: writers are exclusive per path; add shared transactions only for concurrent-writer callers.
    if (!status) for (const auto& [h,other]:files_) if (lower(other->path.string())==lower(host.string()) &&
        (file->writable || other->writable || !(share&1) || !(other->share&1))) { status=0xc0000043; break; }
    if (!status && next_file_>=0x72400000) status=0xc000009a;
    if (!status && file->directory && !exists && !CreateDirectoryW(host.c_str(),nullptr)) status=native_error(GetLastError());
    if (!status && (exists || file->directory)) {
        file->native=CreateFileW(host.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (file->native==INVALID_HANDLE_VALUE) status=native_error(GetLastError());
    }
    if (!status && !file->directory && (file->writable || !exists)) status=stage(*file,!exists || truncating);
    LARGE_INTEGER size{};
    if (!status && !file->directory && !GetFileSizeEx(file->native,&size)) status=native_error(GetLastError());
    if (!status) {
        created=!exists ? 2 : truncating && !file->directory ? (disposition==0 ? 0 : 3) : 1;
        handle=next_file_; next_file_+=4; files_.emplace(handle,std::move(file));
    }
    store(output,handle,4); io_status(io,status,status ? 0 : created); ctx.r3.u64=status;
    std::fprintf(stderr,"CONTENT open path=%s bytes=%lld status=0x%08X handle=0x%08X disposition=%u\n",host.string().c_str(),size.QuadPart,status,handle,disposition);
}
void ContentFiles::transfer(PPCContext& ctx,bool writing) {
    const uint32_t io=ctx.r7.u32,buffer=ctx.r8.u32,length=ctx.r9.u32,offset=ctx.r10.u32;
    // Completion is synchronous; an APC context without a routine (the game passes one) needs no delivery.
    if (ctx.r5.u32) throw std::runtime_error("content file APC routines are unsupported");
    if (io) check(io,8); if (length) check(buffer,length); if (offset) check(offset,8);
    if (overlap(buffer,length,io,io ? 8 : 0)) throw std::runtime_error("overlapping content read outputs");
    auto event=ctx.r4.u32 ? retain_native_event(ctx.r4.u32) : nullptr;
    if (ctx.r4.u32 && !event) { ctx.r3.u64=bad_handle; return; }
    const auto pin=memory_.pin_file_outputs(writing ? 0 : buffer,writing ? 0 : length,io);
    std::vector<uint8_t> bytes(length); if (writing && length) memory_.read(buffer,bytes.data(),length);
    std::lock_guard lock(mutex_);
    const auto found=files_.find(ctx.r3.u32); uint32_t status=found==files_.end() ? bad_handle : 0; DWORD transferred=0;
    if (!status) {
        auto& f=*found->second;
        if (f.directory) status=invalid;
        else if (writing && !f.writable) status=denied;
        else if (!writing && !(f.access&(GENERIC_READ|GENERIC_ALL|FILE_READ_DATA))) status=denied;
        else {
            uint64_t position=offset ? load(offset,8) : f.position;
            if (position==UINT64_MAX && writing) { LARGE_INTEGER size{}; if (!GetFileSizeEx(f.native,&size)) status=native_error(GetLastError()); position=uint64_t(size.QuadPart); }
            else if (position==UINT64_MAX-1) position=f.position;
            if (position>INT64_MAX || length>uint64_t(INT64_MAX)-position) status=invalid;
            if (!status && writing) status=stage(f);
            LARGE_INTEGER distance{}; distance.QuadPart=int64_t(position);
            if (!status && !SetFilePointerEx(f.native,distance,nullptr,FILE_BEGIN)) status=native_error(GetLastError());
            if (!status) {
                const BOOL ok=writing ? WriteFile(f.native,bytes.data(),length,&transferred,nullptr) : ReadFile(f.native,bytes.data(),length,&transferred,nullptr);
                if (!ok) status=native_error(GetLastError());
                else if (!writing && length && !transferred) status=0xc0000011;
                else if (writing && transferred!=length) status=0xc000007f;
                if (!writing && transferred) memory_.write(buffer,bytes.data(),transferred);
                f.position=position+transferred;
                if (writing && transferred) f.dirty=true;
                if (writing && status) f.failure=status;
            }
            std::fprintf(stderr,"CONTENT %s path=%s bytes=%lu position=%llu status=0x%08X\n",writing ? "write" : "read",f.path.string().c_str(),transferred,f.position,status);
        }
    }
    std::atomic_thread_fence(std::memory_order_release); io_status(io,status,transferred);
    if (event && !SetEvent(event.get())) throw std::runtime_error("content file completion signal failed");
    ctx.r3.u64=status;
}
void ContentFiles::query(PPCContext& ctx) {
    const uint32_t io=ctx.r4.u32,output=ctx.r5.u32,kind=ctx.r7.u32;
    const uint32_t size=kind==4 ? 40 : kind==5 ? 24 : kind==14 ? 8 : kind==34 ? 56 : kind==27 ? 4 : 0;
    if (io) check(io,8);
    uint32_t status=!size ? invalid : ctx.r6.u32<size ? 0xc0000004 : 0;
    if (!status) { check(output,size); if (overlap(output,size,io,io ? 8 : 0)) throw std::runtime_error("overlapping content query outputs"); }
    const auto pin=memory_.pin_file_outputs(status ? 0 : output,status ? 0 : size,io);
    std::lock_guard lock(mutex_); const auto it=files_.find(ctx.r3.u32);
    if (!status) status=it==files_.end() ? bad_handle : information(it->second->native,output,kind,it->second->position,it->second->deleting);
    io_status(io,status,status ? 0 : size); ctx.r3.u64=status;
}
void ContentFiles::set_information(PPCContext& ctx) {
    const uint32_t io=ctx.r4.u32,input=ctx.r5.u32,kind=ctx.r7.u32;
    if (io) check(io,8);
    const uint32_t size=kind==4 ? 40 : kind==13 ? 1 : (kind==14 || kind==19 || kind==20) ? 8 : 0;
    uint32_t status=!size ? invalid : ctx.r6.u32<size ? 0xc0000004 : 0;
    if (!status) check(input,size);
    const auto pin=memory_.pin_file_outputs(0,0,io);
    std::lock_guard lock(mutex_); const auto it=files_.find(ctx.r3.u32);
    if (!status && it==files_.end()) status=bad_handle;
    if (!status) {
        auto& f=*it->second;
        if (kind==14) { const auto position=load(input,8); if (position>INT64_MAX) status=invalid; else f.position=position; }
        else if (kind==13) { if (!(f.access&(DELETE|GENERIC_ALL))) status=denied; else f.deleting=load(input,1)!=0; }
        else if (!f.writable || f.directory) status=denied;
        else if (kind==19 || (kind==20 && load(input,8)>INT64_MAX)) {
            if (load(input,8)>INT64_MAX) status=invalid; // Allocation is a hint; EOF is independent.
        }
        else {
            status=stage(f);
            if (!status && kind==20) {
                LARGE_INTEGER size{}; size.QuadPart=int64_t(load(input,8));
                if (size.QuadPart<0) status=invalid;
                else if (!SetFilePointerEx(f.native,size,nullptr,FILE_BEGIN) || !SetEndOfFile(f.native)) status=native_error(GetLastError());
            } else if (!status) {
                FILE_BASIC_INFO basic{};
                basic.CreationTime.QuadPart=int64_t(load(input,8)); basic.LastAccessTime.QuadPart=int64_t(load(input+8,8));
                basic.LastWriteTime.QuadPart=int64_t(load(input+16,8)); basic.ChangeTime.QuadPart=int64_t(load(input+24,8));
                basic.FileAttributes=uint32_t(load(input+32,4));
                if (!SetFileInformationByHandle(f.native,FileBasicInfo,&basic,sizeof(basic))) status=native_error(GetLastError());
            }
            if (!status) f.dirty=true;
            else if (kind==20 && !f.temp.empty()) f.failure=status;
        }
    }
    io_status(io,status); ctx.r3.u64=status;
}
void ContentFiles::query_full_attributes(PPCContext& ctx,const std::string& path) {
    check(ctx.r4.u32,56); const auto pin=memory_.pin_file_outputs(ctx.r4.u32,56,0);
    std::lock_guard lock(mutex_); const auto host=resolve_locked(path);
    if (host.empty()) { ctx.r3.u64=denied; return; }
    for (const auto& [handle,file]:files_) if (lower(file->path.string())==lower(host.string())) {
        ctx.r3.u64=information(file->native,ctx.r4.u32,34,file->position,file->deleting); return;
    }
    const auto native=CreateFileW(host.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (native==INVALID_HANDLE_VALUE) { ctx.r3.u64=native_error(GetLastError()); return; }
    ctx.r3.u64=information(native,ctx.r4.u32,34,0,false); CloseHandle(native);
}
void ContentFiles::flush(PPCContext& ctx) {
    const uint32_t io=ctx.r4.u32; if (io) check(io,8);
    const auto pin=memory_.pin_file_outputs(0,0,io);
    std::lock_guard lock(mutex_); const auto it=files_.find(ctx.r3.u32);
    const auto status=it==files_.end() ? bad_handle : commit(*it->second);
    io_status(io,status); ctx.r3.u64=status;
}
void ContentFiles::close(PPCContext& ctx) {
    std::lock_guard lock(mutex_);
    if (enumerators_.erase(ctx.r3.u32)) { ctx.r3.u64=0; return; }
    const auto it=files_.find(ctx.r3.u32); if (it==files_.end()) { ctx.r3.u64=bad_handle; return; }
    auto& f=*it->second;
    uint32_t status=commit(f);
    if (!status && f.deleting) {
        if (!safe_path(f.path,root_)) status=denied;
        else if (GetFileAttributesW(f.path.c_str())!=INVALID_FILE_ATTRIBUTES &&
            !(f.directory ? RemoveDirectoryW(f.path.c_str()) : DeleteFileW(f.path.c_str()))) status=native_error(GetLastError());
    }
    LARGE_INTEGER size{}; GetFileSizeEx(f.native,&size);
    std::fprintf(stderr,"CONTENT file-close path=%s bytes=%lld status=0x%08X\n",f.path.string().c_str(),size.QuadPart,status);
    if (!status) files_.erase(it); // A failed flush keeps the handle and staging file available for retry.
    ctx.r3.u64=status;
}
void ContentFiles::remove(PPCContext& ctx,const std::string& path) {
    std::lock_guard lock(mutex_); const auto host=resolve_locked(path);
    if (host.empty()) { ctx.r3.u64=denied; return; }
    // A pathname delete must not race a staged generation; open files use disposition information.
    for (const auto& [handle,file]:files_) if (lower(file->path.string())==lower(host.string())) { ctx.r3.u64=0xc0000043; return; }
    const auto attributes=GetFileAttributesW(host.c_str());
    if (attributes==INVALID_FILE_ATTRIBUTES) { ctx.r3.u64=native_error(GetLastError()); return; }
    ctx.r3.u64=(attributes&FILE_ATTRIBUTE_DIRECTORY ? RemoveDirectoryW(host.c_str()) : DeleteFileW(host.c_str())) ? 0 : native_error(GetLastError());
}
}
