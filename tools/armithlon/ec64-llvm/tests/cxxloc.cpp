// Test of the C++ runtime with localization, wide characters and std::filesystem
// (build-runtimes-loc.sh) in the QRX OS One 64 guest. -DQRX_NIX for a program linked with
// nixmain.o (Unix paths: /SYS, /T), otherwise AROS paths (SYS:, T:).
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

#ifdef QRX_NIX
static const char* const kRoot = "/SYS";
static const char* const kTmp  = "/T/cxxloc-dir";
#else
static const char* const kRoot = "SYS:";
static const char* const kTmp  = "T:cxxloc-dir";
#endif

int main() {
  std::cout << "cout: hello " << 42 << ' ' << -7L << ' ' << 3.5 << std::endl;
  std::cerr << "cerr: to stderr" << std::endl;

  std::ostringstream os;
  os << 123456789012LL << ' ' << 0.1 + 0.2 << ' ' << std::setprecision(17) << 0.1 + 0.2 << ' ' << std::fixed
     << std::setprecision(3) << 2.0 / 3 << ' ' << std::hex << 255 << ' ' << std::scientific << 1e300 * 10;
  std::cout << "ostringstream: " << os.str() << std::endl;

  std::istringstream is("17 -4.25 word 0x1f 1e-3");
  int a; double b; std::string w; int h; double e;
  is >> a >> b >> w >> std::hex >> h >> std::dec >> e;
  std::cout << "istringstream: " << a << ' ' << b << ' ' << w << ' ' << h << ' ' << e << " ok=" << bool(is) << std::endl;

  std::locale c = std::locale::classic();
  std::cout << "locale: classic=" << c.name() << " global=" << std::locale().name()
            << " isalpha(x)=" << std::isalpha('x', c) << " toupper=" << std::toupper('q', c)
            << " decimal_point=" << std::use_facet<std::numpunct<char>>(c).decimal_point() << std::endl;
  try {
    std::locale u("C.UTF-8");
    std::cout << "locale C.UTF-8: " << u.name() << std::endl;
    std::locale bad("de_DE.UTF-8");
    std::cout << "locale de_DE: unexpectedly " << bad.name() << std::endl;
  } catch (const std::runtime_error& ex) {
    std::cout << "locale de_DE: runtime_error: " << ex.what() << std::endl;
  }

  std::wstring ws = L"wide ä ";
  ws += std::to_wstring(99);
  std::wostringstream wos;
  wos << ws << L' ' << 1.25 << L' ' << ws.size();
  std::wcout << L"wcout: " << wos.str() << std::endl;
  std::wistringstream wis(L"12 34.5");
  int wi; double wd;
  wis >> wi >> wd;
  std::cout << "wistringstream: " << wi << ' ' << wd << " iswalpha(L'b')=" << std::isalpha(L'b', c)
            << " towupper=" << char(std::toupper(L'z', c)) << std::endl;

  std::regex re(R"((\w+)@(\w+)\.org)");
  std::smatch m;
  std::string s = "mail: user@example.org!";
  bool found = std::regex_search(s, m, re);
  std::cout << "regex: " << found << ' ' << m[1] << ' ' << m[2] << " match=" << std::regex_match("abc123", std::regex("[a-z]+[0-9]+"))
            << " replace=" << std::regex_replace(std::string("a-b-c"), std::regex("-"), "+") << std::endl;
  std::wregex wre(L"[0-9]+");
  std::cout << "wregex: " << std::regex_search(std::wstring(L"ab12"), wre) << std::endl;

  std::error_code ec;
  std::cout << "fs current_path: " << fs::current_path(ec) << " ec=" << ec.message() << std::endl;
  int n = 0;
  for (auto it = fs::directory_iterator(kRoot, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    const auto& de = *it;
    std::error_code e2;
    std::cout << "  " << de.path() << (de.is_directory(e2) ? " <dir>" : "");
    if (de.is_regular_file(e2))
      std::cout << ' ' << de.file_size(e2);
    std::cout << std::endl;
    if (++n == 12)
      break;
  }
  std::cout << "fs directory_iterator(" << kRoot << "): " << n << " entries, ec=" << ec.message() << std::endl;
  fs::path tmp(kTmp);
  bool made = fs::create_directory(tmp, ec);
  std::cout << "fs create_directory " << tmp << ": " << made << " ec=" << ec.message()
            << " exists=" << fs::exists(tmp) << " is_directory=" << fs::is_directory(tmp) << std::endl;
  fs::path f = tmp / "file.txt";
  {
    std::ofstream out(f, std::ios::binary);
    out << "0123456789";
  }
  {
    std::ifstream in(f);
    std::string line;
    std::getline(in, line);
    std::cout << "fstream: read back \"" << line << "\" ok=" << bool(in) << std::endl;
  }
  std::cout << "fs file_size " << f << ": " << fs::file_size(f, ec) << " ec=" << ec.message() << std::endl;
  auto sp = fs::space(tmp, ec);
  std::cout << "fs space: capacity>0=" << (sp.capacity > 0 && sp.capacity != uintmax_t(-1)) << " ec=" << ec.message() << std::endl;
  std::uintmax_t removed = fs::remove_all(tmp, ec);
  std::cout << "fs remove_all: " << removed << " ec=" << ec.message() << " exists=" << fs::exists(tmp) << std::endl;
  try {
    (void)fs::file_size("nonexistent-file-xyz");
  } catch (const fs::filesystem_error& ex) {
    std::cout << "fs filesystem_error: " << ex.what() << std::endl;
  }
  std::cout << "done" << std::endl;
  return 0;
}
