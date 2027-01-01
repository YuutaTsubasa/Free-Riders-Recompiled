// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct PPCContext;
namespace core {
class ContentFiles;
class GuestFiles {
public:
    explicit GuestFiles(const std::filesystem::path& root);
    ~GuestFiles();
    std::filesystem::path resolve(std::string path);
    void open(PPCContext&);
    void open_existing(PPCContext&);
    void read(PPCContext&);
    void query(PPCContext&);
    void query_full_attributes(PPCContext&);
    void set_information(PPCContext&);
    void close(PPCContext&);
    void remove(PPCContext&);
    ContentFiles& content();
private:
    struct File;
    struct AsyncRead;
    std::shared_ptr<File> file(uint32_t handle);
    std::filesystem::path root_;
    std::unique_ptr<ContentFiles> content_;
    std::mutex mutex_;
    std::unordered_map<std::string,std::unordered_map<std::string,std::filesystem::path>> directories_;
    std::unordered_map<uint32_t,std::shared_ptr<File>> files_;
    uint32_t next_handle_ = 0x72000004;
    std::mutex reads_mutex_;
    std::vector<std::unique_ptr<AsyncRead>> reads_;
};
void init_ansi_string(PPCContext&);
void file_open(PPCContext&);
void file_open_existing(PPCContext&);
void file_read(PPCContext&);
void file_write(PPCContext&);
void file_flush(PPCContext&);
void file_delete(PPCContext&);
void file_query(PPCContext&);
void file_query_full_attributes(PPCContext&);
void file_set_information(PPCContext&);
void file_close(PPCContext&);
}
