// The map of LibreOffice's PathSettings (framework/source/services/pathsettings.cxx) with sal's
// OUString as key and LibreOffice's compile flags (build-probe.sh): in soffice.bin,
// m_lPaths[sPath] for the first path ("Help") returned memory with the table's max_load_factor
// (float 1.0) in it instead of a new, empty element. For each key: the hash, bucket count, and
// whether operator[] and find() agree on an element that is freshly initialized.
// Build: tests/build-probe.sh tests/maposl.cxx OUT; run in the guest, prints PASS or FAIL.
#include <cstdio>
#include <unordered_map>
#include <utility>
#include <vector>
#include <rtl/ustring.hxx>

namespace {
struct PathInfo
{
    PathInfo() : bIsSinglePath(false), bIsReadonly(false) {}
    OUString sPathName;
    std::vector<OUString> lInternalPaths;
    std::vector<OUString> lUserPaths;
    OUString sWritePath;
    bool bIsSinglePath;
    bool bIsReadonly;
};
typedef std::unordered_map<OUString, PathInfo> PathHash;

const char* const names[] = { "Help", "Addin", "AutoCorrect", "AutoText", "Backup", "Basic",
    "Bitmap", "Config", "Dictionary", "Favorite", "Filter", "Gallery", "Graphic", "Linguistic",
    "Module", "Palette", "Plugin", "Storage", "Temp", "Template", "UIConfig", "UserConfig",
    "Work", "Classification", "Fingerprint", "Iconset", "Numbertext", nullptr };
}

__attribute__((noinline)) static int fill(PathHash& m)
{
    int bad = 0;
    for (int i = 0; names[i]; i++)
    {
        OUString key = OUString::createFromAscii(names[i]);
        PathInfo a;
        a.sPathName = key;
        a.lInternalPaths.push_back("$(insturl)/" + key);
        a.bIsSinglePath = i % 2;
        std::size_t h = std::hash<OUString>()(key);
        PathInfo& d = m[key];
        bool fresh = d.sPathName.isEmpty() && d.lInternalPaths.empty() && d.lUserPaths.empty()
            && d.sWritePath.isEmpty() && !d.bIsSinglePath && !d.bIsReadonly;
        auto it = m.find(key);
        bool same = it != m.end() && &it->second == &d;
        std::printf("%-15s hash %016zx buckets %zu bucket %zu size %zu %s %s\n", names[i], h,
                    m.bucket_count(), m.bucket(key), m.size(), fresh ? "fresh" : "NOT-FRESH",
                    same ? "same" : "DIFFERENT");
        if (!fresh || !same)
            bad++;
        else
            d = std::move(a);
    }
    for (int i = 0; names[i]; i++)
    {
        auto it = m.find(OUString::createFromAscii(names[i]));
        if (it == m.end() || it->second.lInternalPaths.size() != 1)
        {
            std::printf("%s lost\n", names[i]);
            bad++;
        }
    }
    return bad;
}

int main()
{
    PathHash m;
    int bad = fill(m);
    std::printf("%d bad\n%s\n", bad, bad ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
