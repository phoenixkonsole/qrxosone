// The pattern of LibreOffice's PathSettings::impl_updatePath, where soffice.bin crashed in the
// guest (m_lPaths[sPath] = std::move(aPath), a vector<OUString> member released a bogus element):
// an unordered_map of a struct with strings, two vectors and two bools, filled with
// m[key] = std::move(value) and read back. Single-threaded: a FAIL here is the compiler or libc++,
// a PASS points to the heap (threads) instead.
// Build: m68k64-aros-c++ -O2 mapmove.cpp -o MapMove; run in the guest, prints PASS or FAIL.
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct PathInfo
{
    PathInfo() : bIsSinglePath(false), bIsReadonly(false) {}
    std::string sPathName;
    std::vector<std::string> lInternalPaths;
    std::vector<std::string> lUserPaths;
    std::string sWritePath;
    bool bIsSinglePath;
    bool bIsReadonly;
};

__attribute__((noinline)) PathInfo make(int i)
{
    PathInfo p;
    p.sPathName = "Path" + std::to_string(i);
    for (int k = 0; k < i % 4; k++)
        p.lInternalPaths.push_back("$(insturl)/share/internal/" + std::to_string(i * 10 + k));
    for (int k = 0; k < i % 3; k++)
        p.lUserPaths.push_back("$(userurl)/user/" + std::to_string(i * 10 + k));
    p.sWritePath = "$(userurl)/write/" + std::to_string(i);
    p.bIsSinglePath = i % 2;
    p.bIsReadonly = i % 5 == 0;
    return p;
}

int main()
{
    std::unordered_map<std::string, PathInfo> m;
    int bad = 0;
    for (int round = 0; round < 3; round++)
        for (int i = 0; i < 60; i++)
        {
            PathInfo p = make(i + round);
            std::string key = "Path" + std::to_string(i);
            m[key] = std::move(p);
        }
    for (int i = 0; i < 60; i++)
    {
        PathInfo const& p = m["Path" + std::to_string(i)];
        PathInfo want = make(i + 2);
        if (p.lInternalPaths != want.lInternalPaths || p.lUserPaths != want.lUserPaths
            || p.sWritePath != want.sWritePath || p.bIsSinglePath != want.bIsSinglePath
            || p.bIsReadonly != want.bIsReadonly)
        {
            std::printf("entry %d differs\n", i);
            bad++;
        }
    }
    std::printf("%zu entries, %d bad\n%s\n", m.size(), bad, bad ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
