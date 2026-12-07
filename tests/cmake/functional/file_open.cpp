// functional_file_open: read_file_utf8() (ofxsFileOpen.h, the FILEOPEN component, #348) reads a whole file at a
// UTF-8 path, through fopen_utf8.
//
// What it checks, in the current directory:
// - a file with a UTF-8 name (non-ASCII letters, CJK), written with fopen_utf8 in mode "wb", is read back in mode
//   "rb" byte for byte: more than one read buffer, with NUL bytes and CRLF;
// - an empty file reads as true and an empty string (the previous contents are cleared);
// - a missing file reads as false, and leaves the contents;
// - on Windows, a file with that name created natively (_wfsopen of the UTF-16 name) is read, so that a wrong
//   UTF-8 to UTF-16 conversion, which a write and a read through fopen_utf8 would both make, fails; and a text
//   file read in mode "r" has its CRLF converted to LF (RichText and OCL read in "r");
// - on POSIX, reading a directory (".") is a read error, which reads as false; and a read closes its file (the
//   lowest free file descriptor is the same before and after);
// - exists_utf8 and remove_utf8 see and remove the UTF-8 names.
// Why: OFX file params are UTF-8, and on Windows the narrow C and C++ file APIs take the ANSI code page: openfx-arena's
// RichText, ReadCDR and OCL read their files through this helper, which was arena's own.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <string>
#ifdef _WIN32
#include <share.h> // _SH_DENYNO
#include <wchar.h> // _wfsopen
#else
#include <fcntl.h> // open
#include <unistd.h> // close
#endif

#include "ofxsFileOpen.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s\n", what);
    }
}

// write contents to the file at the UTF-8 path, in binary mode
bool
writeFile(const char* path,
          const std::string& contents)
{
    std::FILE* f = OFX::fopen_utf8(path, "wb");
    if (!f) {
        return false;
    }
    const bool ok = std::fwrite(contents.data(), 1, contents.size(), f) == contents.size();

    return (std::fclose(f) == 0) && ok;
}
} // namespace

int
main()
{
    // names with e acute, two CJK characters and one, in UTF-8
    const char* const name = "functional_file_open_\xc3\xa9t\xc3\xa9_\xe6\x97\xa5\xe6\x9c\xac.bin";
    const char* const emptyName = "functional_file_open_vide_\xe7\xa9\xba.bin";
    const char* const missingName = "functional_file_open_absent_\xc3\xa9.bin";
    OFX::remove_utf8(name);
    OFX::remove_utf8(emptyName);
    OFX::remove_utf8(missingName);

    // more than the 16384 bytes of a read, with NUL bytes and CRLF
    std::string data;
    for (int i = 0; i < 40000; ++i) {
        data.push_back( static_cast<char>( (i * 37) % 256 ) );
    }
    data += std::string("\r\nend\0", 6);
    check(writeFile(name, data), "the UTF-8 name is written");
    check(OFX::exists_utf8(name), "the UTF-8 name exists");
    std::string contents = "previous";
    check(OFX::read_file_utf8(name, "rb", &contents), "the UTF-8 name is read");
    check(contents == data, "its contents are read byte for byte");

    check(writeFile(emptyName, std::string()), "the empty file is written");
    contents = "previous";
    check(OFX::read_file_utf8(emptyName, "rb", &contents) && contents.empty(), "the empty file reads as empty");

    contents = "previous";
    check(!OFX::read_file_utf8(missingName, "rb", &contents), "a missing file is not read");
    check(contents == "previous", "a missing file leaves the contents");

#ifdef _WIN32
    // the same name, created natively: the UTF-8 name must convert to this UTF-16 name
    const char* const nativeName = "functional_file_open_natif_\xc3\xa9t\xc3\xa9_\xe6\x97\xa5\xe6\x9c\xac.bin";
    OFX::remove_utf8(nativeName);
    if (std::FILE* f = ::_wfsopen(L"functional_file_open_natif_\u00e9t\u00e9_\u65e5\u672c.bin", L"wb", _SH_DENYNO)) {
        std::fputs("native", f);
        std::fclose(f);
    }
    contents.clear();
    check(OFX::read_file_utf8(nativeName, "rb", &contents) && contents == "native", "a natively created name is read");
    check(OFX::remove_utf8(nativeName) == 0, "the natively created name is removed");

    // mode "r": CRLF reads as LF on Windows
    const char* const textName = "functional_file_open_texte_\xc3\xa9.txt";
    check(writeFile(textName, "a\r\nb"), "the text file is written");
    check(OFX::read_file_utf8(textName, "r", &contents) && contents == "a\nb", "mode r converts CRLF to LF");
    check(OFX::remove_utf8(textName) == 0, "the text file is removed");
#else
    // a directory opens on POSIX, and its read fails (EISDIR): a read error
    contents = "previous";
    check(!OFX::read_file_utf8(".", "rb", &contents), "a read error reads as false");

    // the lowest free file descriptor (that of /dev/null, opened then closed), before and after reads (a file left
    // open would take it)
    const auto lowestFreeFd = []() {
        const int fd = ::open("/dev/null", O_RDONLY);
        if (fd >= 0) {
            ::close(fd);
        }

        return fd;
    };
    const int fdBefore = lowestFreeFd();
    check(OFX::read_file_utf8(name, "rb", &contents) && !OFX::read_file_utf8(".", "rb", &contents) &&
          !OFX::read_file_utf8(missingName, "rb", &contents), "the reads");
    check(fdBefore >= 0 && lowestFreeFd() == fdBefore, "a read closes its file");
#endif

    check(OFX::remove_utf8(name) == 0 && OFX::remove_utf8(emptyName) == 0, "the UTF-8 names are removed");
    check(!OFX::exists_utf8(name) && !OFX::exists_utf8(emptyName), "the removed names don't exist");
    std::printf("file open: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
