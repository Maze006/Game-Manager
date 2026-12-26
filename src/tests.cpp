// Starts no games. Built and run by `build.cmd test`.
#include "library.h"

#include <windows.h>
#include <cstdio>
#include <cstring>

static int failed = 0;
#define CHECK(x) do { if (!(x)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)
template <class F> static bool refuses(F f) {
    try { f(); } catch (const FormatError&) { return true; }
    return false;
}

static std::string varint(unsigned n) {
    std::string s;
    for (; n > 127; n >>= 7) s += (char)(n & 127 | 128);
    return s + (char)n;
}
static std::string license(unsigned package, unsigned owner) {
    std::string body = "\x08" + varint(package) + "\x60" + varint(owner);
    return "\x12" + varint(body.size()) + body;
}
static void put(const std::wstring& path, const std::string& text) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

int main() {
    Node v = parseVdf(R"("a" { "path" "D:\\Games" "B" { "c" "say \"hi\"" } "n" "42" })");
    CHECK(v["a"]["path"].value == "D:\\Games");
    CHECK(v["A"]["b"]["C"].value == "say \"hi\"");
    CHECK(v["a"]["n"].number() == 42);
    CHECK(!v["a"]["missing"]["deeper"]);

    Node j = parseJson(R"({"a":[1,{"b":"\u00e9\ud83d\ude00\/"}],"t":true,"z":null,"e":[]})");
    CHECK(j["a"].kids.size() == 2 && j["a"].kids[1]["b"].value == "\xC3\xA9\xF0\x9F\x98\x80/");
    CHECK(j["t"].value == "true" && !j["z"] && j["e"].kids.empty());
    CHECK(refuses([] { parseJson("{\"a\":[1,"); }));
    CHECK(refuses([] { parseJson(std::string(5000, '[')); }));

    std::string plain = "\x08\x01" + license(10, 777) + license(20, 888) + license(20, 777) + "sum!";
    std::string hidden = scramble(plain, 777);
    auto owners = parseLicenses(hidden, 777);
    CHECK(owners.size() == 2 && owners[10] == std::set<unsigned>{777} && (owners[20] == std::set<unsigned>{777, 888}));
    CHECK(refuses([&] { parseLicenses(hidden, 778); }));

    CHECK(refuses([] { parsePackages(std::string(8, 1)); }));
    CHECK(refuses([] { parseAppinfo(std::string(64, 0)); }));
    CHECK(refuses([] { parseAppinfo(std::string("\x2a\x44\x56\x07", 4) + std::string(80, '\x01')); }));

    CHECK(parseTime("1970-01-02T00:00:01Z") == 86401);
    CHECK(parseTime("2026-12-26T10:14:00.908240900+00:00") == 1798280040);
    CHECK(parseTime("2026-12-26T15:44:00+05:30") == 1798280040);
    CHECK(parseTime("") == 0);

    CHECK(fillCommand(L"\"C:\\a b\\steam.exe\" -- \"%1\"", "steam://rungameid/5") ==
          L"\"C:\\a b\\steam.exe\" -- \"steam://rungameid/5\"");
    CHECK(fillCommand(L"x \"%1\"", "steam://run\" -bad").empty());
    CHECK(fillCommand(L"x", "steam://rungameid/5").empty());

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring root = std::wstring(temp) + L"game-library-test-" + wide(num(GetCurrentProcessId()));
    std::wstring made;
    for (const wchar_t* part : {L"", L"\\cache", L"\\cache\\prod", L"\\cache\\prod\\account", L"\\cache\\prod\\account\\me"})
        CreateDirectoryW((made = root + part).c_str(), nullptr);
    auto item = [](std::string n, const char* owned) {
        return "{\"appId\":{\"namespaceId\":\"n\",\"itemId\":\"i" + n + "\",\"appName\":\"" + n +
               "\"},\"title\":\"" + n + "\",\"owned\":" + owned + "}";
    };
    std::wstring files[] = {made + L"\\library-cache.json", root + L"\\cache\\prod\\catalog-cache.json",
                            root + L"\\installations.jsonl"};
    put(files[0], "{\"items\":[" + item("here", "true") + "," + item("away", "true") + "," + item("kit", "true") +
                      "," + item("refunded", "false") + "]}");
    put(files[1], R"({"items":{"ikit":{"item":{"categories":[{"path":"engines"}]}}}})");
    std::string dir = narrow(root), escaped;
    for (char c : dir) escaped += c == '\\' ? "\\\\" : std::string(1, c);
    put(files[2], "{\"installationId\":\"1\",\"namespace\":\"n\",\"itemId\":\"ihere\",\"artifactId\":\"here\","
                  "\"version\":\"1\",\"dir\":\"" + escaped + "\"}\n");
    Library epic;
    scanEpic(epic, root);
    CHECK(epic.warnings.empty() && epic.games.size() == 2);
    if (epic.games.size() == 2) {
        CHECK(epic.games[0].installed && epic.games[0].uri == "com.epicgames.launcher://apps/n%3Aihere%3Ahere?action=launch&silent=true");
        CHECK(!epic.games[1].installed && epic.games[1].uri.find("action=install") != std::string::npos);
    }
    for (auto& f : files) DeleteFileW(f.c_str());
    for (const wchar_t* part : {L"\\cache\\prod\\account\\me", L"\\cache\\prod\\account", L"\\cache\\prod", L"\\cache", L""})
        RemoveDirectoryW((root + part).c_str());

    // Games on a drive.
    std::vector<std::wstring> folders, made2;
    auto put2 = [&](const std::wstring& path, const std::string& text) {
        for (size_t at = root.size(); (at = path.find(L'\\', at + 1)) != std::wstring::npos;)
            if (CreateDirectoryW(path.substr(0, at).c_str(), nullptr)) folders.push_back(path.substr(0, at));
        put(path, text);
        made2.push_back(path);
    };
    const std::wstring drive = root + L"\\drive";
    CreateDirectoryW(root.c_str(), nullptr);
    folders.push_back(root);
    put2(drive + L"\\mine\\crab-fight\\Crab Fight.exe", "x");
    put2(drive + L"\\mine\\crab-fight\\CrabFightSetup.exe", "bigger");
    put2(drive + L"\\mine\\unity\\UnityPlayer.dll", "x");
    put2(drive + L"\\mine\\unity\\UnityCrashHandler64.exe", "biggest of all");
    put2(drive + L"\\mine\\unity\\Other Name.exe", "x");
    put2(drive + L"\\mine\\godot\\Tiny.exe", "x");
    put2(drive + L"\\mine\\godot\\Tiny.pck", "x");
    put2(drive + L"\\web\\demo\\index.html", "<title>Cats &amp; Dogs</title><canvas></canvas>");
    put2(drive + L"\\web\\demo\\game.js", "");
    put2(drive + L"\\web\\site\\index.html", "<title>A site</title><canvas></canvas>");
    put2(drive + L"\\tools\\thing\\convert.exe", "x");
    put2(drive + L"\\steamapps\\common\\Doom\\Doom.exe", "x");
    put2(drive + L"\\epic\\Viewer\\Viewer.exe", "x");
    put2(drive + L"\\XboxGames\\Gone\\Content\\MicrosoftGame.config", "<Identity Name=\"No.Such.Package\"/><Executable Id=\"Game\"/>");
    auto titles = [&] {
        std::vector<Game> found;
        scanDrives(found, {drive}, {drive + L"\\epic\\Viewer"}, root);
        std::set<std::wstring> t;
        for (auto& g : found) t.insert(g.title);
        return t;
    };
    CHECK((titles() == std::set<std::wstring>{L"Crab Fight", L"Other Name", L"Tiny", L"Cats & Dogs"}));
    MyGames mine;
    mine.hide(drive + L"\\mine\\godot\\tiny.exe");
    mine.add(drive + L"\\tools\\thing\\convert.exe");
    mine.save(root);
    CHECK((titles() == std::set<std::wstring>{L"Crab Fight", L"Other Name", L"convert", L"Cats & Dogs"}));
    mine = MyGames::load(root);
    mine.add(drive + L"\\mine\\godot\\Tiny.exe");
    CHECK(mine.hidden.empty() && mine.added.size() == 2);
    DeleteFileW((root + L"\\my-games.txt").c_str());

    // BlueStacks.
    put2(root + L"\\program\\HD-Player.exe", "x");
    put2(root + L"\\engine\\Pie64\\AppCache\\com.a.b.png", "x");
    put2(root + L"\\engine\\Pie64\\AppCache\\AppCache.json",
         R"([{"appLabel":"A Game","category":"Strategy","package":"com.a.b"},{"appLabel":"Mail","category":"Communication","package":"com.m"},)"
         R"({"appLabel":"Bad","category":"","package":"x\" --evil"}])");
    Library blue;
    scanBlueStacks(blue, root, root + L"\\engine", root + L"\\program");
    CHECK(blue.games.size() == 1);
    if (blue.games.size() == 1) {
        CHECK(blue.games[0].title == L"A Game" && blue.games[0].icon && blue.games[0].installed);
        CHECK(blue.games[0].uri == "--instance Pie64 --cmd launchApp --package \"com.a.b\" --source desktop_shortcut");
    }
    for (auto& f : made2) DeleteFileW(f.c_str());
    for (size_t i = folders.size(); i--;) RemoveDirectoryW(folders[i].c_str());
    CHECK(!isFolder(root));

    printf(failed ? "%d checks failed\n" : "all checks passed\n", failed);
    return failed != 0;
}
