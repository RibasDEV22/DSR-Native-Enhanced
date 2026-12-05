#include "hle/temporary_save.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iterator>
int main(){
    using namespace dsr::hle::fs::session;
    std::string rel;
    assert(Relative("/foo\\bar",rel)&&rel=="foo/bar");
    assert(Relative("/",rel)&&rel.empty());
    assert(!Relative("../save",rel));
    assert(!Relative("TEMPORARY/session-x",rel));
    assert(!Relative("./temporary",rel));
    assert(Under("/save","/save/character")&&!Under("/save","/save2/character"));
    char pattern[]="/tmp/dsrm-save-XXXXXX";assert(mkdtemp(pattern));
    disk::path root(pattern),personal=root/"save",temp=personal/"temporary",copy=temp/"session-test";
    disk::create_directories(copy);
    disk::create_directories(personal/"nested");
    std::ofstream(personal/"DRAKS0005.sl2")<<"original";
    std::ofstream(personal/"nested"/"data")<<"nested";
    std::ofstream(temp/"old-session")<<"never copied";
    std::error_code ec;
    assert(CopySnapshot(personal,copy,ec)&&!ec);
    assert(disk::is_regular_file(copy/"nested"/"data"));
    assert(!disk::exists(copy/"temporary"));
    assert(SafeRelativePath(personal,"nested/data"));
    assert(SafeRelativePath(copy,"new-file"));
    assert(!SafeRelativePath(personal,"temporary/session-test"));
    disk::create_symlink(personal/"DRAKS0005.sl2",copy/"escape");
    assert(!SafeRelativePath(copy,"escape"));
    disk::remove(copy/"escape");
    std::ofstream(copy/"DRAKS0005.sl2")<<"guest";
    std::ifstream original(personal/"DRAKS0005.sl2");
    std::string value((std::istreambuf_iterator<char>(original)),{});
    assert(value=="original");
    assert(!CopySnapshot(personal,copy,ec));
    disk::remove_all(root);
}
