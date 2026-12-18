// SPDX-License-Identifier: GPL-3.0-or-later
// Observable ABI ported from Free-Riders-Recompiled fcf9b77 guest_files.cpp,
// asset_files.cpp and ansi_string.cpp (GPL-3.0-or-later).
#include "guest_files.h"
#include "guest_services.h"
#include "guest_threads.h"
#include "guest_device.h"
#include "content_files.h"
#include "local_profile.h"
#include "achievements.h"
#include "runtime.h"
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <malloc.h>

namespace core {
static std::string lower(std::string value) {
    for (auto& c:value) if (c>='A' && c<='Z') c+= 'a'-'A';
    return value;
}
static bool contained(const std::filesystem::path& path, const std::filesystem::path& root) {
    const auto p=lower(path.generic_string()), r=lower(root.generic_string());
    return p.size()>r.size() && p.compare(0,r.size(),r)==0 && p[r.size()]=='/';
}
static void checked(uint32_t address, uint32_t size) {
    if (!address || !guest_thread->memory->is_committed(address,size))
        throw std::runtime_error("invalid file/string guest buffer");
}
static bool overlaps(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) {
    return uint64_t(a)<uint64_t(b)+bn && uint64_t(b)<uint64_t(a)+an;
}
static void io_status(uint32_t io, uint32_t status, uint32_t bytes) {
    if (io) { store(io,status,4); store(io+4,bytes,4); }
}
static auto file_staging(uint32_t length, uint32_t alignment) {
    auto* data=static_cast<uint8_t*>(_aligned_malloc(std::max(length,1u),
        std::max(size_t(alignment)+1,sizeof(void*))));
    if (!data) throw std::bad_alloc();
    return std::unique_ptr<uint8_t,decltype(&_aligned_free)>(data,&_aligned_free);
}
static void publish_file_read(GuestMemory& memory, uint32_t buffer, const uint8_t* data,
                              uint32_t bytes, uint32_t io, uint32_t status) {
    memory.write(buffer,data,bytes);
    std::atomic_thread_fence(std::memory_order_release);
    if (io) {
        const uint32_t result[]{__builtin_bswap32(status),__builtin_bswap32(bytes)};
        memory.write(io,result,sizeof(result));
    }
}
void init_ansi_string(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32, input=ctx.r4.u32;
    checked(output,8);
    uint32_t length=0;
    if (input) for (;;) {
        if (uint64_t(input)+length>=GuestMemory::size) throw std::runtime_error("ANSI string address wraps");
        checked(input+length,1);
        if (!load(input+length,1)) break;
        if (++length>65534) throw std::runtime_error("ANSI string too long");
    }
    store(output,length,2); store(output+2,input ? length+1 : 0,2); store(output+4,input,4);
}
static std::string object_path(uint32_t attributes) {
    checked(attributes,12);
    const uint32_t root=uint32_t(load(attributes,4)), name=uint32_t(load(attributes+4,4));
    if ((root && root!=0xfffffffd) || load(attributes+8,4)!=0x40)
        throw std::runtime_error("unsupported file object attributes");
    checked(name,8);
    const uint32_t length=uint32_t(load(name,2)), maximum=uint32_t(load(name+2,2)), data=uint32_t(load(name+4,4));
    if (!length || length>4096 || maximum<length) throw std::runtime_error("invalid counted file path");
    checked(data,length);
    std::string path(length,'\0');
    guest_thread->memory->read(data,path.data(),length);
    return path;
}
struct GuestFiles::File {
    HANDLE native;
    bool asynchronous=false;
    DWORD sector=0,alignment=0;
    std::mutex mutex;
    explicit File(HANDLE handle):native(handle) {}
    ~File() { CloseHandle(native); }
};
// Async completion contract from upstream guest_async_files.cpp (GPL-3.0).
struct GuestFiles::AsyncRead {
    GuestMemory* memory=nullptr;
    std::shared_ptr<File> file;
    std::shared_ptr<void> event;
    std::shared_ptr<const GuestMemory::PendingWrite> pin;
    uint64_t offset=0;
    uint32_t buffer=0,length=0,io=0;
    std::atomic<bool> finished{false};
    PTP_WORK work=nullptr;
    HANDLE native_event=nullptr;
    ~AsyncRead() {
        if (work) { WaitForThreadpoolWorkCallbacks(work,FALSE); CloseThreadpoolWork(work); }
        if (native_event) CloseHandle(native_event);
    }
    static void CALLBACK run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) {
        auto& request=*static_cast<AsyncRead*>(context);
        try {
            uint32_t status=0,bytes=0;
            auto staging=file_staging(request.length,request.file->alignment);
            {
                DWORD transferred=0;
                OVERLAPPED native{};
                native.Offset=uint32_t(request.offset); native.OffsetHigh=uint32_t(request.offset>>32);
                native.hEvent=request.native_event;
                if (!ReadFile(request.file->native,staging.get(),request.length,&transferred,&native)) {
                    auto error=GetLastError();
                    if (error==ERROR_IO_PENDING) {
                        if (GetOverlappedResult(request.file->native,&native,&transferred,TRUE)) error=ERROR_SUCCESS;
                        else error=GetLastError();
                    }
                    if (error==ERROR_HANDLE_EOF) status=0xc0000011;
                    else if (error) throw std::runtime_error("native asynchronous read error: "+std::to_string(error));
                }
                bytes=transferred;
            }
            if (request.length && !bytes) status=0xc0000011;
            publish_file_read(*request.memory,request.buffer,staging.get(),bytes,request.io,status);
            if (!SetEvent(request.event.get())) throw std::runtime_error("native file completion event failed");
            request.pin.reset();
            request.finished.store(true,std::memory_order_release);
        } catch (const std::exception& error) {
            std::fprintf(stderr,"BOOT async-file-stop io=0x%08X buffer=0x%08X bytes=%u reason=%s\n",
                request.io,request.buffer,request.length,error.what());
            fail_native_worker(error.what());
        }
    }
};
GuestFiles::GuestFiles(const std::filesystem::path& root):root_(std::filesystem::canonical(root)) {
    if (!std::filesystem::is_directory(root_)) throw std::runtime_error("asset root is not a directory");
}
GuestFiles::~GuestFiles() = default;
ContentFiles& GuestFiles::content() {
    std::lock_guard lock(mutex_);
    if (!content_) {
        const auto root=std::filesystem::weakly_canonical(save_directory());
        if (root==root_ || contained(root,root_)) throw std::runtime_error("save directory must be outside game assets");
        content_=std::make_unique<ContentFiles>(*guest_thread->memory,root);
    }
    return *content_;
}
std::filesystem::path GuestFiles::resolve(std::string path) {
    std::replace(path.begin(),path.end(),'\\','/');
    if (lower(path.substr(0,6))!="game:/" || path.size()<=6)
        throw std::runtime_error("expected game:/ asset path");
    std::lock_guard lock(mutex_);
    auto current=root_;
    for (size_t begin=6;begin<path.size();) {
        const auto end=path.find('/',begin);
        const auto part=path.substr(begin,end==std::string::npos ? end : end-begin);
        if (part.empty() || part=="." || part==".." || part.back()=='.' || part.back()==' ' ||
            part.find_first_of(":*?<>\"|")!=std::string::npos ||
            std::any_of(part.begin(),part.end(),[](unsigned char c){return c<32 || c>=127;}))
            throw std::runtime_error("unsafe asset path component");
        const auto key=current.generic_string();
        auto found=directories_.find(key);
        if (found==directories_.end()) {
            std::unordered_map<std::string,std::filesystem::path> listing;
            if (std::filesystem::is_directory(current)) for (const auto& item:std::filesystem::directory_iterator(current))
                if (!listing.emplace(lower(item.path().filename().string()),item.path()).second)
                    throw std::runtime_error("ambiguous case-insensitive asset name");
            found=directories_.emplace(key,std::move(listing)).first;
        }
        const auto entry=found->second.find(lower(part));
        if (entry==found->second.end()) return {};
        current=std::filesystem::canonical(entry->second);
        if (!contained(current,root_)) throw std::runtime_error("asset path escapes mount root");
        if (end==std::string::npos) return current;
        begin=end+1;
        if (begin==path.size()) throw std::runtime_error("empty trailing asset component");
    }
    throw std::runtime_error("empty asset path");
}
std::shared_ptr<GuestFiles::File> GuestFiles::file(uint32_t handle) {
    std::lock_guard lock(mutex_);
    const auto found=files_.find(handle);
    return found==files_.end() ? nullptr : found->second;
}
static uint32_t open_error(DWORD error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND: return 0xc0000034;
    case ERROR_PATH_NOT_FOUND: return 0xc000003a;
    case ERROR_ACCESS_DENIED: return 0xc0000022;
    case ERROR_SHARING_VIOLATION: return 0xc0000043;
    case ERROR_INVALID_NAME: return 0xc0000033;
    default: throw std::runtime_error("native asset open failed: "+std::to_string(error));
    }
}
static void verify_opened_path(HANDLE native, const std::filesystem::path& root, bool allow_directory) {
    std::wstring final(32768,L'\0');
    const DWORD count=GetFinalPathNameByHandleW(native,final.data(),DWORD(final.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if (!count || count>=final.size()) throw std::runtime_error("cannot verify opened asset path");
    final.resize(count);
    if (final.starts_with(L"\\\\?\\")) final.erase(0,4);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!contained(std::filesystem::path(final),root) || GetFileType(native)!=FILE_TYPE_DISK ||
        !GetFileInformationByHandle(native,&info) || (!allow_directory && (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)))
        throw std::runtime_error("opened asset escapes mount or has an unsupported type");
}
static void write_network_information(HANDLE native, uint32_t output) {
    FILE_BASIC_INFO basic{}; FILE_STANDARD_INFO standard{};
    if (!GetFileInformationByHandleEx(native,FileBasicInfo,&basic,sizeof(basic)) ||
        !GetFileInformationByHandleEx(native,FileStandardInfo,&standard,sizeof(standard)))
        throw std::runtime_error("native asset information failed");
    const uint64_t values[]{uint64_t(basic.CreationTime.QuadPart),uint64_t(basic.LastAccessTime.QuadPart),
        uint64_t(basic.LastWriteTime.QuadPart),uint64_t(basic.ChangeTime.QuadPart),
        uint64_t(standard.AllocationSize.QuadPart),uint64_t(standard.EndOfFile.QuadPart)};
    for (unsigned i=0;i<6;++i) store(output+i*8,values[i],8);
    store(output+48,basic.FileAttributes,4); store(output+52,0,4);
}
void GuestFiles::query_full_attributes(PPCContext& ctx) {
    if (local_profile().enabled) {
        const auto path=object_path(ctx.r3.u32);
        if (content().claims(path)) { content().query_full_attributes(ctx,path); return; }
    }
    const uint32_t output=ctx.r4.u32;
    checked(output,56);
    const auto name=object_path(ctx.r3.u32);
    std::fprintf(stderr,"BOOT file-query path=%s\n",name.c_str());
    const auto path=resolve(name);
    if (path.empty()) { ctx.r3.u64=0xc0000034; return; }
    const auto native=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if (native==INVALID_HANDLE_VALUE) { ctx.r3.u64=open_error(GetLastError()); return; }
    File retained(native);
    verify_opened_path(native,root_,true);
    write_network_information(native,output);
    ctx.r3.u64=0;
}
void GuestFiles::open(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32, access=ctx.r4.u32, attributes=ctx.r5.u32, io=ctx.r6.u32;
    checked(output,4); checked(io,8);
    if (overlaps(output,4,io,8)) throw std::runtime_error("overlapping file open outputs");
    if (uint64_t(ctx.r1.u32)+84+4>GuestMemory::size) throw std::runtime_error("file open stack wraps");
    checked(ctx.r1.u32+84,4);
    const uint32_t options=uint32_t(load(ctx.r1.u32+84,4));
    if (local_profile().enabled) {
        const auto path=object_path(attributes);
        if (content().claims(path)) { content().open(ctx,path,options); return; }
    }
    if ((access!=0x80100080 && access!=0x80120089) || ctx.r7.u32 ||
        (ctx.r8.u32 && ctx.r8.u32!=0x80) || ctx.r9.u32>7 || ctx.r10.u32!=1 ||
        !(options&0x40) || (options&~0x6e) || ((options&0x20) && (options&8))) {
        std::fprintf(stderr,"FILE unsupported-open access=0x%X allocation=0x%X attributes=0x%X share=0x%X disposition=0x%X options=0x%X\n",
            access,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32,ctx.r10.u32,options);
        throw std::runtime_error("unsupported read-only file access/options");
    }
    const auto name=object_path(attributes);
    const auto path=resolve(name);
    uint32_t status=0, handle=0xffffffff;
    if (path.empty()) status=0xc0000034;
    else {
        const bool asynchronous=!(options&0x20);
        const DWORD flags=FILE_ATTRIBUTE_NORMAL | (asynchronous ? FILE_FLAG_OVERLAPPED : 0) |
            ((options&8) ? FILE_FLAG_NO_BUFFERING : 0);
        const auto native=CreateFileW(path.c_str(),GENERIC_READ,ctx.r9.u32,nullptr,OPEN_EXISTING,flags,nullptr);
        if (native==INVALID_HANDLE_VALUE) {
            status=open_error(GetLastError());
        } else {
            auto retained=std::make_shared<File>(native);
            retained->asynchronous=asynchronous;
            if (options&8) {
                wchar_t volume[MAX_PATH]{};
                DWORD cluster=0,free_clusters=0,total_clusters=0;
                if (!GetVolumePathNameW(path.c_str(),volume,MAX_PATH) ||
                    !GetDiskFreeSpaceW(volume,&cluster,&retained->sector,&free_clusters,&total_clusters) || !retained->sector)
                    throw std::runtime_error("cannot query unbuffered file sector size");
                FILE_ALIGNMENT_INFO alignment{};
                if (!GetFileInformationByHandleEx(native,FileAlignmentInfo,&alignment,sizeof(alignment)))
                    throw std::runtime_error("cannot query native file alignment");
                retained->alignment=alignment.AlignmentRequirement;
            }
            verify_opened_path(native,root_,false);
            std::lock_guard lock(mutex_);
            if (local_profile().enabled && next_handle_>=0x72200000) throw std::runtime_error("asset handle range exhausted");
            handle=next_handle_; next_handle_+=4; files_.emplace(handle,std::move(retained));
        }
    }
    store(output,handle,4); io_status(io,status,status ? 0 : 1); ctx.r3.u64=status;
    std::fprintf(stderr,"BOOT file-open path=%s status=0x%08X handle=0x%08X\n",name.c_str(),status,handle);
    if(!status && guest_thread->device)guest_thread->device->pso_archive(name);
}
void GuestFiles::read(PPCContext& ctx) {
    if (local_profile().enabled && ContentFiles::is_handle(ctx.r3.u32)) { content().transfer(ctx,false); return; }
    const uint32_t io=ctx.r7.u32, buffer=ctx.r8.u32, length=ctx.r9.u32, offset=ctx.r10.u32;
    if (io) checked(io,8);
    if (length) checked(buffer,length);
    if (io && length && overlaps(io,8,buffer,length)) throw std::runtime_error("overlapping file read outputs");
    if (offset) checked(offset,8);
    const auto retained=file(ctx.r3.u32);
    if (!retained) { ctx.r3.u64=0xc0000008; return; }
    if (retained->asynchronous) {
        if (!io || !offset || !ctx.r4.u32 || ctx.r5.u32)
            throw std::runtime_error("async file read requires event, IO status, explicit offset and no APC");
        auto event=retain_native_event(ctx.r4.u32);
        if (!event) { ctx.r3.u64=0xc0000008; return; }
        const uint64_t position=load(offset,8);
        if (position>INT64_MAX || (retained->sector && (position%retained->sector || length%retained->sector)) ||
            (reinterpret_cast<uintptr_t>(guest_thread->memory->base()+buffer)&retained->alignment))
            throw std::runtime_error("invalid asynchronous file offset/sector alignment");
        auto request=std::make_unique<AsyncRead>();
        request->memory=guest_thread->memory; request->file=retained; request->event=std::move(event);
        request->buffer=buffer; request->length=length; request->io=io; request->offset=position;
        request->pin=guest_thread->memory->pin_file_outputs(buffer,length,io);
        request->native_event=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if (!request->native_event) throw std::runtime_error("cannot create native file IO event");
        request->work=CreateThreadpoolWork(AsyncRead::run,request.get(),nullptr);
        if (!request->work) throw std::runtime_error("cannot create native file completion work");
        std::lock_guard lock(reads_mutex_);
        std::erase_if(reads_,[](const auto& read) { return read->finished.load(std::memory_order_acquire); });
        reads_.reserve(reads_.size()+1);
        if (!ResetEvent(request->event.get())) throw std::runtime_error("native file event reset failed");
        io_status(io,0x103,0);
        const auto work=request->work;
        reads_.push_back(std::move(request));
        SubmitThreadpoolWork(work);
        ctx.r3.u64=0x103;
        return;
    }
    if (ctx.r4.u32 || ctx.r5.u32 || ctx.r6.u32) throw std::runtime_error("completion on synchronous file is unsupported");
    const auto pin=guest_thread->memory->pin_file_outputs(buffer,length,io);
    std::lock_guard lock(retained->mutex);
    if (offset) {
        LARGE_INTEGER position{}; position.QuadPart=int64_t(load(offset,8));
        if (position.QuadPart!=-2 && (position.QuadPart<0 || !SetFilePointerEx(retained->native,position,nullptr,FILE_BEGIN))) {
            io_status(io,0xc000000d,0); ctx.r3.u64=0xc000000d; return;
        }
    }
    uint32_t status=0;
    auto staging=file_staging(length,retained->alignment);
    DWORD transferred=0;
    if (!ReadFile(retained->native,staging.get(),length,&transferred,nullptr)) throw std::runtime_error("native asset read failed");
    if (length && !transferred) status=0xc0000011;
    publish_file_read(*guest_thread->memory,buffer,staging.get(),transferred,io,status); ctx.r3.u64=status;
}
void GuestFiles::query(PPCContext& ctx) {
    if (local_profile().enabled && ContentFiles::is_handle(ctx.r3.u32)) { content().query(ctx); return; }
    const uint32_t io=ctx.r4.u32, output=ctx.r5.u32, length=ctx.r6.u32, kind=ctx.r7.u32;
    if (kind!=34 && kind!=27) throw std::runtime_error("unsupported file information class: "+std::to_string(kind));
    const uint32_t size=kind==34 ? 56 : 4;
    if (length<size) { ctx.r3.u64=0xc0000004; return; }
    checked(output,size); if (io) checked(io,8);
    if (io && overlaps(io,8,output,size)) throw std::runtime_error("overlapping file information outputs");
    const auto retained=file(ctx.r3.u32);
    if (!retained) { ctx.r3.u64=0xc0000008; return; }
    if (kind==27) { store(output,0,4); io_status(io,0xc000000d,0); ctx.r3.u64=0xc000000d; return; }
    write_network_information(retained->native,output);
    io_status(io,0,56); ctx.r3.u64=0;
}
void GuestFiles::close(PPCContext& ctx) {
    if (ach::is_enumerator_handle(ctx.r3.u32)) { ctx.r3.u64=ach::release_enumerator(ctx.r3.u32) ? 0 : 0xc0000008; return; }
    if (local_profile().enabled && ContentFiles::is_handle(ctx.r3.u32)) { content().close(ctx); return; }
    std::lock_guard lock(mutex_);
    ctx.r3.u64=files_.erase(ctx.r3.u32) ? 0 : 0xc0000008;
}
void GuestFiles::set_information(PPCContext& ctx) {
    if (local_profile().enabled && ContentFiles::is_handle(ctx.r3.u32)) { content().set_information(ctx); return; }
    const uint32_t io=ctx.r4.u32, input=ctx.r5.u32;
    if (ctx.r7.u32!=14) throw std::runtime_error("unsupported set-file information class: "+std::to_string(ctx.r7.u32));
    if (ctx.r6.u32<8) { ctx.r3.u64=0xc0000004; return; }
    checked(input,8); if (io) checked(io,8);
    const auto position=load(input,8);
    const auto retained=file(ctx.r3.u32);
    if (!retained) { ctx.r3.u64=0xc0000008; return; }
    if (retained->asynchronous) throw std::runtime_error("asynchronous file has no current position");
    if (position>INT64_MAX) { ctx.r3.u64=0xc000000d; return; }
    std::lock_guard lock(retained->mutex);
    LARGE_INTEGER distance{}; distance.QuadPart=int64_t(position);
    if (!SetFilePointerEx(retained->native,distance,nullptr,FILE_BEGIN)) throw std::runtime_error("native asset seek failed");
    io_status(io,0,0); ctx.r3.u64=0;
}
static GuestFiles& mounted() {
    if (!guest_thread->files) throw std::runtime_error("asset mount required: core.exe <image> <assets>");
    return *guest_thread->files;
}
void GuestFiles::open_existing(PPCContext& ctx) {
    const auto path=object_path(ctx.r5.u32);
    if (!content().claims(path)) { ctx.r3.u64=0xc0000022; return; }
    const auto options=ctx.r8.u32;
    ctx.r9.u64=ctx.r7.u32; ctx.r10.u64=1; ctx.r7.u64=0; ctx.r8.u64=0;
    content().open(ctx,path,options);
}
void GuestFiles::remove(PPCContext& ctx) {
    const auto path=object_path(ctx.r3.u32);
    if (!content().claims(path)) { ctx.r3.u64=0xc0000022; return; }
    content().remove(ctx,path);
}
void file_open(PPCContext& ctx) { mounted().open(ctx); }
void file_open_existing(PPCContext& ctx) { mounted().open_existing(ctx); }
void file_read(PPCContext& ctx) { mounted().read(ctx); }
void file_write(PPCContext& ctx) {
    if (ContentFiles::is_handle(ctx.r3.u32)) mounted().content().transfer(ctx,true);
    else ctx.r3.u64=0xc0000022;
}
void file_flush(PPCContext& ctx) {
    if (ContentFiles::is_handle(ctx.r3.u32)) mounted().content().flush(ctx);
    else ctx.r3.u64=0xc0000022;
}
void file_delete(PPCContext& ctx) { mounted().remove(ctx); }
void file_query(PPCContext& ctx) { mounted().query(ctx); }
void file_query_full_attributes(PPCContext& ctx) { mounted().query_full_attributes(ctx); }
void file_set_information(PPCContext& ctx) { mounted().set_information(ctx); }
void file_close(PPCContext& ctx) { if (!close_guest_thread(ctx) && !close_native_object(ctx)) mounted().close(ctx); }
}
