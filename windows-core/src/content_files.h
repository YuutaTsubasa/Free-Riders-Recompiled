// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class GuestMemory;
struct PPCContext;
namespace core {
class ContentFiles {
public:
    ContentFiles(GuestMemory&,std::filesystem::path);
    ~ContentFiles();
    static bool is_handle(uint32_t h) { return h>=0x72300000 && h<0x72500000; }
    bool claims(std::string path);
    std::filesystem::path resolve(std::string path);
    uint32_t create(uint64_t owner,uint32_t root,uint32_t data,uint32_t flags,uint32_t disposition,uint32_t license);
    uint32_t unmount(uint32_t root);
    uint32_t creator(uint64_t owner,uint32_t data,uint32_t output,uint32_t xuid);
    uint32_t device_data(uint32_t device,uint32_t output);
    uint32_t create_enumerator(uint64_t owner,uint32_t device,uint32_t type,uint32_t flags,uint32_t count,uint32_t size,uint32_t output);
    uint32_t create_device_enumerator(uint32_t type,uint32_t flags,uint32_t count,uint32_t size,uint32_t output);
    uint32_t enumerate(uint32_t handle,uint32_t buffer,uint32_t bytes,uint32_t count,uint32_t& transferred);
    void open(PPCContext&,const std::string& path,uint32_t options);
    void transfer(PPCContext&,bool writing);
    void query(PPCContext&);
    void set_information(PPCContext&);
    void query_full_attributes(PPCContext&,const std::string& path);
    void flush(PPCContext&);
    void close(PPCContext&);
    void remove(PPCContext&,const std::string& path);
private:
    struct File;
    struct Enumeration { uint32_t stride=0,limit=0; size_t position=0; std::vector<uint8_t> records; };
    std::string root_name(uint32_t);
    std::filesystem::path package_path(uint64_t,uint32_t,const std::string&);
    std::filesystem::path resolve_locked(std::string);
    uint32_t commit(File&);
    uint32_t stage(File&,bool truncate=false);
    GuestMemory& memory_;
    std::filesystem::path root_;
    std::mutex mutex_;
    std::map<std::string,std::filesystem::path> mounts_;
    std::map<uint32_t,std::unique_ptr<File>> files_;
    std::map<uint32_t,Enumeration> enumerators_;
    uint32_t next_file_=0x72300004,next_enumerator_=0x72400004;
};
}
