// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "photo_mode.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace core::live::photo {
struct SavedCamera {std::string label;Camera camera;};
inline std::string camera_line(const SavedCamera& saved) {
    std::ostringstream out;out.imbue(std::locale::classic());out<<std::setprecision(std::numeric_limits<double>::max_digits10);
    out<<"photo_camera_v1 "<<std::quoted(saved.label);
    for(double v:saved.camera.v)out<<' '<<v;
    out<<' '<<saved.camera.fov<<' '<<saved.camera.speed<<' '<<saved.camera.orbit;
    for(double v:saved.camera.target)out<<' '<<v;
    return out.str();
}
inline SavedCamera read_camera(std::string_view line) {
    std::istringstream in{std::string(line)};in.imbue(std::locale::classic());
    SavedCamera saved;std::string tag;unsigned orbit=0;
    in>>tag>>std::quoted(saved.label);
    auto& c=saved.camera;for(double& v:c.v)in>>v;
    in>>c.fov>>c.speed>>orbit;for(double& v:c.target)in>>v;
    const auto finite=[](double v){return std::isfinite(v) && std::abs(v)<=std::numeric_limits<float>::max();};
    if(!in || tag!="photo_camera_v1" || saved.label.empty() || saved.label.size()>128 ||
       saved.label.find_first_of("\r\n")!=std::string::npos || c.speed>2 || orbit>1 ||
       !(c.fov==0 || (c.fov>=20 && c.fov<=90)) || !std::all_of(c.v.begin(),c.v.end(),finite) ||
       !std::all_of(c.target.begin(),c.target.end(),finite) || (orbit && c.radius()<0.05))
        throw std::runtime_error("invalid photo_camera_v1 line");
    in>>std::ws;if(!in.eof())throw std::runtime_error("extra photo camera fields");
    c.orbit=orbit!=0;return saved;
}
class CameraFile {
    std::filesystem::path path_;
    size_t next_=0;
    std::vector<SavedCamera> read(bool missing=false) const {
        std::ifstream input(path_,std::ios::binary);
        if(!input) {
            if(missing && !std::filesystem::exists(path_))return {};
            throw std::runtime_error("cannot read photo camera file");
        }
        std::vector<SavedCamera> out;std::string line;
        while(std::getline(input,line)) {
            if(line.find_first_not_of(" \t\r")==std::string::npos || line.starts_with('#'))continue;
            out.push_back(read_camera(line));
        }
        if(!input.eof())throw std::runtime_error("photo camera read failed");
        return out;
    }
public:
    explicit CameraFile(std::filesystem::path path):path_(std::move(path)) {}
    size_t append(const Camera& camera) {
        const auto index=read(true).size();
        const auto line=camera_line({"camera-"+std::to_string(index),camera});read_camera(line);
        std::ofstream output(path_,std::ios::binary|std::ios::app);
        // A preceding newline also accepts a hand-edited file with no final newline.
        output<<'\n'<<line<<'\n';output.close();
        if(!output)throw std::runtime_error("photo camera append failed");
        return index;
    }
    std::pair<int,SavedCamera> next() {
        const auto saved=read();
        if(saved.empty() || saved.size()>INT_MAX)throw std::runtime_error("photo camera file has no usable poses");
        const auto index=next_%saved.size();next_=index+1;
        return {int(index),saved[index]};
    }
};
}
