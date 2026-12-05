#pragma once
#include <filesystem>
#include <string>
#include <system_error>
#include <cctype>
namespace dsr::hle::fs::session {
namespace disk=std::filesystem;
inline constexpr const char* kFolder="temporary";
inline bool Reserved(std::string part){
    for(char& c:part)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return part==kFolder;
}
inline bool Under(const std::string& root,const std::string& path){
    return !root.empty()&&(path==root||(path.size()>root.size()&&
        path.compare(0,root.size(),root)==0&&path[root.size()]=='/'));
}
// The guest cannot escape its save mount or address the snapshot container.
inline bool Relative(std::string input,std::string& out){
    out.clear();
    for(char& c:input)if(c=='\\')c='/';
    size_t at=0;
    while(at<input.size()){
        size_t end=input.find('/',at);if(end==std::string::npos)end=input.size();
        auto part=input.substr(at,end-at);at=end+1;
        if(part.empty()||part==".")continue;
        if(part==".."||(out.empty()&&Reserved(part)))return false;
        if(!out.empty())out+='/';
        out+=part;
    }
    return true;
}
// Source is quiesced by the HLE barrier. Destination is new and empty.
// No symlinks or overwrites; the temporary container is excluded.
inline bool CopySnapshot(const disk::path& source,const disk::path& dest,std::error_code& ec,bool top=true){
    if(!disk::is_directory(disk::symlink_status(source,ec))||ec)return false;
    disk::directory_iterator it(source,ec),end;
    if(ec)return false;
    for(;it!=end;it.increment(ec)){
        if(ec)return false;
        const auto name=it->path().filename();
        if(top&&Reserved(name.string()))continue;
        const auto target=dest/name;
        const auto st=it->symlink_status(ec);
        if(ec)return false;
        if(disk::is_directory(st)){
            if(!disk::create_directory(target,ec)||ec||!CopySnapshot(it->path(),target,ec,false))return false;
        }else if(disk::is_regular_file(st)){
            if(!disk::copy_file(it->path(),target,disk::copy_options::none,ec)||ec)return false;
            const auto expected=disk::file_size(it->path(),ec);if(ec)return false;
            const auto actual=disk::file_size(target,ec);if(ec||expected!=actual)return false;
        }else{
            ec=std::make_error_code(std::errc::operation_not_supported);return false;
        }
    }
    return !ec;
}
}
