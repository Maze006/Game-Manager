#include "library.h"

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

using std::string;
using std::wstring;

// ---------- small helpers ----------

wstring wide(const string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring out(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

string narrow(const wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    string out(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

string num(long long n) {
    char text[24];
    _i64toa(n, text, 10);
    return text;
}

bool isFile(const wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool isFolder(const wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool readFile(const wstring& path, string& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(f, nullptr), got = 0;
    bool ok = size != INVALID_FILE_SIZE && size < 64u << 20;
    if (ok) {
        out.resize(size);
        ok = !size || (ReadFile(f, &out[0], size, &got, nullptr) && got == size);
    }
    CloseHandle(f);
    return ok;
}

// Names in a folder that match a pattern such as L"C:\\x\\*.vdf".
static std::vector<wstring> list(const wstring& pattern, bool folders) {
    std::vector<wstring> names;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(pattern.c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (!!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == folders && d.cFileName[0] != L'.')
            names.push_back(d.cFileName);
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return names;
}

static uint64_t modified(const wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return (uint64_t)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime;
}

static wstring registryText(HKEY root, const wchar_t* path, const wchar_t* name) {
    HKEY key;
    // The 64-bit view: BlueStacks does not write to the 32-bit one this program would get.
    if (RegOpenKeyExW(root, path, 0, KEY_READ | KEY_WOW64_64KEY, &key)) return L"";
    wchar_t text[1024];
    DWORD size = sizeof(text) - sizeof(wchar_t), type = 0;
    LONG error = RegQueryValueExW(key, name, nullptr, &type, (BYTE*)text, &size);
    RegCloseKey(key);
    if (error || (type != REG_SZ && type != REG_EXPAND_SZ)) return L"";
    text[size / sizeof(wchar_t)] = 0;
    return text;
}

// ---------- tree ----------

const Node& Node::operator[](const char* name) const {
    static const Node none;
    for (const Node& k : kids)
        if (!_stricmp(k.key.c_str(), name)) return k;
    return none;
}

long long Node::number() const { return _atoi64(value.c_str()); }

// Bounds-checked reader: a damaged file raises FormatError instead of reading past the end.
struct Reader {
    const string& d;
    size_t p, end;
    Reader(const string& data, size_t at = 0) : d(data), p(at), end(data.size()) { need(0); }
    void need(size_t n) const {
        if (p > end || n > end - p) throw FormatError("file is cut short");
    }
    unsigned char byte() { need(1); return (unsigned char)d[p++]; }
    uint32_t u32() { need(4); uint32_t v; memcpy(&v, &d[p], 4); p += 4; return v; }
    uint64_t u64() { need(8); uint64_t v; memcpy(&v, &d[p], 8); p += 8; return v; }
    string text() {
        size_t e = d.find('\0', p);
        if (e == string::npos || e >= end) throw FormatError("text without an end");
        string s = d.substr(p, e - p);
        p = e + 1;
        return s;
    }
    uint64_t varint() {
        uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            unsigned char b = byte();
            v |= (uint64_t)(b & 127) << shift;
            if (b < 128) return v;
        }
        throw FormatError("bad number");
    }
};

const int MAX_DEPTH = 64;

static void vdfBody(const string& s, size_t& p, Node& into, int depth) {
    if (depth > MAX_DEPTH) throw FormatError("nested too deeply");
    string token, key;
    bool haveKey = false;
    while (p < s.size()) {
        char c = s[p++];
        if (c == '"') {
            token.clear();
            while (p < s.size() && s[p] != '"') {
                if (s[p] == '\\' && p + 1 < s.size()) p++;
                token += s[p++];
            }
            p++;
            if (haveKey) {
                into.kids.emplace_back();
                into.kids.back().key.swap(key);
                into.kids.back().value.swap(token);
            } else {
                key.swap(token);
            }
            haveKey = !haveKey;
        } else if (c == '{') {
            into.kids.emplace_back();
            into.kids.back().key.swap(key);
            haveKey = false;
            vdfBody(s, p, into.kids.back(), depth + 1);
        } else if (c == '}') {
            return;
        }
    }
}

Node parseVdf(const string& text) {
    Node root;
    size_t p = 0;
    vdfBody(text, p, root, 0);
    return root;
}

static void binaryBody(Reader& r, const std::vector<string>* keys, Node& into, int depth) {
    if (depth > MAX_DEPTH) throw FormatError("nested too deeply");
    for (;;) {
        int kind = r.byte();
        if (kind == 8) return;
        into.kids.emplace_back();
        Node& n = into.kids.back();
        if (keys) {
            uint32_t i = r.u32();
            if (i >= keys->size()) throw FormatError("unknown key");
            n.key = (*keys)[i];
        } else {
            n.key = r.text();
        }
        switch (kind) {
            case 0: binaryBody(r, keys, n, depth + 1); break;
            case 1: n.value = r.text(); break;
            case 2: case 3: case 4: case 6: n.value = num((int32_t)r.u32()); break;
            case 7: case 10: n.value = num((long long)r.u64()); break;
            default: throw FormatError("unknown value type");
        }
    }
}

struct Json {
    const string& s;
    size_t p = 0;
    explicit Json(const string& text) : s(text) {}

    char peek() {
        while (p < s.size() && strchr(" \t\r\n", s[p]) && s[p]) p++;
        if (p >= s.size()) throw FormatError("JSON is cut short");
        return s[p];
    }
    unsigned hex4() {
        if (p + 4 > s.size()) throw FormatError("JSON is cut short");
        unsigned v = strtoul(s.substr(p, 4).c_str(), nullptr, 16);
        p += 4;
        return v;
    }
    string text() {
        if (peek() != '"') throw FormatError("JSON text expected");
        string out;
        for (p++; p < s.size() && s[p] != '"';) {
            char c = s[p++];
            if (c != '\\') { out += c; continue; }
            if (p >= s.size()) break;
            switch (c = s[p++]) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': case 'f': break;
                case 'u': {
                    wstring w(1, (wchar_t)hex4());
                    if (w[0] >= 0xD800 && w[0] < 0xDC00 && s.compare(p, 2, "\\u") == 0) {
                        p += 2;
                        w += (wchar_t)hex4();
                    }
                    out += narrow(w);
                    break;
                }
                default: out += c;
            }
        }
        if (p++ >= s.size()) throw FormatError("JSON is cut short");
        return out;
    }
    void value(Node& into, int depth) {
        if (depth > MAX_DEPTH) throw FormatError("nested too deeply");
        char c = peek();
        if (c == '"') {
            into.value = text();
        } else if (c == '{' || c == '[') {
            char close = c == '{' ? '}' : ']';
            p++;
            while (peek() != close) {
                into.kids.emplace_back();
                if (c == '{') {
                    into.kids.back().key = text();
                    if (peek() != ':') throw FormatError("JSON ':' expected");
                    p++;
                }
                value(into.kids.back(), depth + 1);
                if (peek() == ',') p++;
                else if (peek() != close) throw FormatError("JSON ',' expected");
            }
            p++;
        } else {
            size_t start = p;
            while (p < s.size() && !strchr(",]} \t\r\n", s[p])) p++;
            if (p == start) throw FormatError("JSON value expected");
            into.value = s.substr(start, p - start);
            if (into.value == "null") into.value.clear();
        }
    }
};

Node parseJson(const string& text) {
    Node root;
    Json(text).value(root, 0);
    return root;
}

// ---------- Steam formats ----------

std::map<unsigned, std::vector<unsigned>> parsePackages(const string& data) {
    std::map<unsigned, std::vector<unsigned>> out;
    Reader r(data);
    if (r.u32() != 0x06565528) throw FormatError("packageinfo.vdf has an unknown version");
    r.u32();
    for (;;) {
        unsigned package = r.u32();
        if (package == 0xFFFFFFFF) return out;
        r.need(32);
        r.p += 32;  // sha1, change number, access token
        Node body;
        binaryBody(r, nullptr, body, 0);
        const Node& named = body.at(num(package));
        const Node& apps = (named ? named : body)["appids"];
        for (const Node& a : apps.kids) out[package].push_back((unsigned)a.number());
    }
}

std::map<unsigned, Node> parseAppinfo(const string& data) {
    std::map<unsigned, Node> out;
    Reader head(data);
    if (head.u32() != 0x0756442A) throw FormatError("appinfo has an unknown version");
    head.p = 16;
    uint32_t count = head.u32(), indexSize = head.u32();
    head.u32();  // number of keys
    uint32_t keysSize = head.u32();
    if (!count) return out;

    const size_t index = 44;
    Reader keyText(data, index + indexSize);
    keyText.need(keysSize);
    size_t body = keyText.p + keysSize;
    std::vector<string> keys;
    while (keyText.p < body) keys.push_back(keyText.text());

    for (uint32_t i = 0; i < count; i++) {
        Reader entry(data, index + (size_t)i * (indexSize / count));
        uint32_t app = entry.u32(), offset = entry.u32();
        Reader r(data, body + offset);
        r.need(20);
        r.p += 20;  // sha1
        Node tree;
        binaryBody(r, &keys, tree, 0);
        const Node& named = tree["appinfo"];
        // Only the parts used below are kept, the rest is large.
        const Node& common = (named ? named : tree)["common"];
        Node kept;
        for (const char* key : {"name", "type", "library_assets_full", "header_image"})
            if (common[key]) kept.kids.push_back(common[key]);
        out[app] = std::move(kept);
    }
    return out;
}

// Valve's uniform random stream (Park-Miller with a shuffle table) hides licensecache.
string scramble(const string& data, unsigned account) {
    const uint64_t M = 2147483647;
    uint64_t state = account ? account : 1, table[32], out;
    for (int j = 39; j >= 0; j--) {
        state = 16807 * state % M;
        if (j < 32) table[j] = state;
    }
    out = table[0];
    const uint64_t limit = M - (M + 1) % 95;
    string result = data;
    for (char& c : result) {
        do {
            state = 16807 * state % M;
            size_t slot = (size_t)(out / (1 + (M - 1) / 32));
            out = table[slot];
            table[slot] = state;
        } while (out > limit);
        c ^= (char)(out % 95 + 32);
    }
    return result;
}

static void protobuf(const string& data, const std::function<void(int, uint64_t, const string&)>& field) {
    Reader r(data);
    while (r.p < r.end) {
        uint64_t tag = r.varint(), value = 0;
        string bytes;
        switch (tag & 7) {
            case 0: value = r.varint(); break;
            case 1: value = r.u64(); break;
            case 5: value = r.u32(); break;
            case 2: {
                uint64_t n = r.varint();
                if (n > r.end) throw FormatError("licensecache could not be read");
                r.need((size_t)n);
                bytes = data.substr(r.p, (size_t)n);
                r.p += (size_t)n;
                break;
            }
            default: throw FormatError("licensecache could not be read");
        }
        field((int)(tag >> 3), value, bytes);
    }
}

std::map<unsigned, std::set<unsigned>> parseLicenses(const string& data, unsigned account) {
    string plain = scramble(data, account);
    if (plain.size() < 6 || plain.compare(0, 2, "\x08\x01")) throw FormatError("licensecache could not be read");
    plain.resize(plain.size() - 4);  // checksum
    std::map<unsigned, std::set<unsigned>> out;
    protobuf(plain, [&](int field, uint64_t, const string& bytes) {
        if (field != 2) return;
        unsigned package = 0, owner = account;
        protobuf(bytes, [&](int f, uint64_t v, const string&) {
            if (f == 1) package = (unsigned)v;
            if (f == 12) owner = (unsigned)v;
        });
        out[package].insert(owner);
    });
    return out;
}

// ---------- Steam library ----------

static wstring steamCover(const wstring& cache, const string& name) {
    string path = name;
    std::replace(path.begin(), path.end(), '/', '\\');
    if (isFile(cache + wide(path))) return cache + wide(path);
    std::vector<wstring> folders = list(cache + L"*", true);
    folders.insert(folders.begin(), L"");
    for (const wchar_t* file : {L"library_600x900.jpg", L"library_capsule.jpg"})
        for (const wstring& folder : folders) {
            wstring full = cache + (folder.empty() ? L"" : folder + L"\\") + file;
            if (isFile(full)) return full;
        }
    return L"";
}

void scanSteam(Library& out, wstring root) {
    if (root.empty()) root = registryText(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    std::replace(root.begin(), root.end(), L'/', L'\\');
    if (root.empty() || !isFolder(root)) {
        out.warnings.push_back(L"Steam is not installed for this Windows user.");
        return;
    }
    root += L"\\";

    // The account that used Steam last.
    wstring user;
    uint64_t newest = 0;
    for (const wstring& name : list(root + L"userdata\\*", true)) {
        uint64_t t = modified(root + L"userdata\\" + name + L"\\config\\localconfig.vdf");
        if (name != L"0" && t > newest) newest = t, user = name;
    }
    string text;
    wstring config = root + L"userdata\\" + user + L"\\config\\";
    if (user.empty() || !readFile(config + L"localconfig.vdf", text)) {
        out.warnings.push_back(L"No Steam account has signed in on this PC yet.");
        return;
    }
    const unsigned account = wcstoul(user.c_str(), nullptr, 10);
    std::map<unsigned, wstring> members;
    std::map<unsigned, std::pair<int, long long>> usage;
    {
        Node tree = parseVdf(text);
        const Node& store = tree["UserLocalConfigStore"];
        for (const Node& m : store["FamilyGroup"]["members"].kids)
            members[(unsigned)m["accountid"].number()] = wide(m["name"].value);
        for (const Node& a : store["Software"]["Valve"]["Steam"]["apps"].kids)
            usage[strtoul(a.key.c_str(), nullptr, 10)] = {(int)a["Playtime"].number(), a["LastPlayed"].number()};
    }

    // Who owns each app this account may use.
    std::map<unsigned, std::set<unsigned>> owners;
    try {
        string packages, licenses;
        if (!readFile(root + L"appcache\\packageinfo.vdf", packages) || !readFile(config + L"licensecache", licenses))
            throw FormatError("missing");
        auto contents = parsePackages(packages);
        for (const auto& license : parseLicenses(licenses, account))
            if (license.first)  // package 0 is Steam's own tools
                for (unsigned app : contents[license.first])
                    owners[app].insert(license.second.begin(), license.second.end());
    } catch (const FormatError&) {
        owners.clear();
        out.warnings.push_back(L"Could not read the Steam licence list, so only installed Steam games are shown.");
    }

    // What is installed, in every Steam library folder.
    std::map<unsigned, string> installed;
    if (readFile(root + L"steamapps\\libraryfolders.vdf", text)) {
        Node folders = parseVdf(text);
        for (const Node& f : folders["libraryfolders"].kids) {
            if (!f["path"]) continue;
            wstring apps = wide(f["path"].value) + L"\\steamapps\\";
            for (const wstring& name : list(apps + L"appmanifest_*.acf", false)) {
                if (!readFile(apps + name, text)) continue;
                Node manifest = parseVdf(text);
                const Node& state = manifest["AppState"];
                if (!(state["StateFlags"].number() & 4)) continue;
                unsigned app = (unsigned)state["appid"].number();
                installed[app] = state["name"].value;
                long long owner = state["LastOwner"].number() - 76561197960265728LL;
                if (!owners.count(app)) owners[app] = {owner > 0 ? (unsigned)owner : account};
            }
        }
    }

    std::set<unsigned> seen;
    auto add = [&](unsigned app, const Node& info) {
        auto owner = owners.find(app);
        if (owner == owners.end() || !seen.insert(app).second) return;
        auto local = installed.find(app);
        Game g;
        g.title = wide(info["name"] ? info["name"].value : local != installed.end() ? local->second : "");
        const string type = info["type"] ? info["type"].value : "game";
        if (g.title.empty() || (_stricmp(type.c_str(), "game") && _stricmp(type.c_str(), "demo") &&
                                _stricmp(type.c_str(), "beta"))) return;
        const string id = num(app);
        g.id = "steam-" + id;
        g.installed = local != installed.end();
        if (!owner->second.count(account)) {
            g.family = L"Steam Family";
            for (unsigned o : owner->second)
                if (members.count(o) && !members[o].empty()) { g.family = members[o]; break; }
        }
        auto use = usage.find(app);
        if (use != usage.end()) g.minutes = use->second.first, g.lastPlayed = use->second.second;

        const Node& images = info["library_assets_full"]["library_capsule"]["image"];
        string image = images["english"] ? images["english"].value
                     : images.kids.empty() ? "library_600x900.jpg" : images.kids[0].value;
        string header = info["header_image"]["english"] ? info["header_image"]["english"].value : "header.jpg";
        g.cover = steamCover(root + L"appcache\\librarycache\\" + wide(id) + L"\\", image);
        const string cdn = "https://shared.steamstatic.com/store_item_assets/steam/apps/" + id + "/";
        if (g.cover.empty()) g.urls = {cdn + image, cdn + header};
        g.uri = (g.installed ? "steam://rungameid/" : "steam://install/") + id;
        out.games.push_back(std::move(g));
    };

    // Shards are read and dropped one at a time to keep memory low.
    for (const wstring& name : list(root + L"appcache\\appinfo\\*.vdf", false)) {
        if (!readFile(root + L"appcache\\appinfo\\" + name, text)) continue;
        try {
            for (const auto& app : parseAppinfo(text)) add(app.first, app.second);
        } catch (const FormatError&) {
            out.warnings.push_back(L"Skipped an unreadable Steam file: " + name);
        }
    }
    for (const auto& app : installed) add(app.first, Node());
}

// ---------- Epic library ----------

long long parseTime(const string& iso) {
    int y, mo, d, h, mi, s;
    if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6) return 0;
    // Days since 1970 in the Gregorian calendar.
    y -= mo <= 2;
    long long era = y / 400, yoe = y - era * 400;
    long long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    long long t = days * 86400 + h * 3600 + mi * 60 + s;
    size_t zone = iso.find_first_of("+-", 19);
    int zh, zm;
    if (zone != string::npos && sscanf(iso.c_str() + zone + 1, "%d:%d", &zh, &zm) == 2)
        t -= (iso[zone] == '-' ? -1 : 1) * (zh * 3600 + zm * 60);
    return t;
}

static Node loadJson(const wstring& path) {
    string text;
    if (!readFile(path, text)) return Node();
    try {
        return parseJson(text);
    } catch (const FormatError&) {
        return Node();
    }
}

void scanEpic(Library& out, wstring root) {
    if (root.empty()) root = registryText(HKEY_CURRENT_USER, L"Software\\Epic Games\\EpicGamesLauncher", L"AppDataPath");
    if (root.empty()) {
        wchar_t local[MAX_PATH] = L"";
        GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
        root = wstring(local) + L"\\com.epicgames.eglv2";
    }
    root += L"\\";

    const wstring accounts = root + L"cache\\prod\\account\\";
    wstring user;
    uint64_t newest = 0;
    for (const wstring& name : list(accounts + L"*", true)) {
        uint64_t t = modified(accounts + name + L"\\library-cache.json");
        if (t > newest) newest = t, user = name;
    }
    if (user.empty()) {
        out.warnings.push_back(L"No Epic library found. Open the Epic Games Launcher once, sign in, then rescan.");
        return;
    }
    Node library = loadJson(accounts + user + L"\\library-cache.json");
    if (!library["items"]) {
        out.warnings.push_back(L"The Epic library file could not be read. Open the Epic Games Launcher, then rescan.");
        return;
    }

    // Install log: the last line for each install wins. "version" appears once an install has finished.
    std::map<string, string> latest;
    string log;
    readFile(root + L"installations.jsonl", log);
    for (size_t at = 0; at < log.size();) {
        size_t end = std::min(log.find('\n', at), log.size());
        try {
            Node line = parseJson(log.substr(at, end - at));
            if (line["installationId"] && line["dir"]) out.folders.push_back(wide(line["dir"].value));
            if (line["installationId"])
                latest[line["installationId"].value] =
                    line["version"] && isFolder(wide(line["dir"].value))
                        ? line["namespace"].value + ":" + line["itemId"].value + ":" + line["artifactId"].value : "";
        } catch (const FormatError&) {
        }
        at = end + 1;
    }
    std::set<string> installed;
    for (const auto& i : latest) installed.insert(i.second);

    std::map<string, long long> seconds;
    {
        Node playtime = loadJson(accounts + user + L"\\playtime-cache.json");
        for (const Node& p : playtime["items"].kids) seconds[p["artifactId"].value] = p["totalTime"].number();
    }
    Node lastPlayed = loadJson(root + L"last-played.json");
    Node catalog = loadJson(root + L"cache\\prod\\catalog-cache.json");

    for (const Node& item : library["items"].kids) {
        const Node& app = item["appId"];
        const string ns = app["namespaceId"].value, id = app["itemId"].value, name = app["appName"].value;
        if (item["owned"].value != "true" || ns.empty() || id.empty() || name.empty()) continue;
        const Node& details = catalog["items"].at(id)["item"];
        // "engines" are modding kits; an item missing from the catalog is kept.
        const auto& kinds = details["categories"].kids;
        if (!kinds.empty() && std::none_of(kinds.begin(), kinds.end(),
                                           [](const Node& c) { return c["path"].value == "games"; })) continue;
        const string key = ns + ":" + id + ":" + name;
        Game g;
        g.id = "epic-" + name;
        g.store = EPIC;
        g.installed = installed.count(key) != 0;
        g.title = wide(item["title"] ? item["title"].value : details["title"] ? details["title"].value : name);
        g.minutes = (int)((seconds[name] + 30) / 60);
        g.lastPlayed = parseTime(lastPlayed.at(narrow(user)).at(key).value);
        for (const Node& image : details["keyImages"].kids) {
            if (image["type"].value != "DieselGameBoxTall") continue;
            wstring file = root + L"images\\" + wide(image["md5"].value) + L".jpg";
            if (isFile(file)) g.cover = file;
            else if (image["url"]) g.urls = {image["url"].value + "?w=360&h=480&resize=1"};
            break;
        }
        g.uri = "com.epicgames.launcher://apps/" + ns + "%3A" + id + "%3A" + name +
                (g.installed ? "?action=launch&silent=true" : "?action=install&silent=true");
        out.games.push_back(std::move(g));
    }
}

// ---------- games outside Steam and Epic ----------

static bool same(const wstring& a, const wstring& b) { return !lstrcmpiW(a.c_str(), b.c_str()); }
static bool has(const std::vector<wstring>& all, const wstring& one) {
    return std::any_of(all.begin(), all.end(), [&](const wstring& x) { return same(x, one); });
}
static wstring lower(wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}
static wstring fileName(const wstring& path) { return path.substr(path.find_last_of(L'\\') + 1); }
static wstring parent(const wstring& path) { return path.substr(0, path.find_last_of(L'\\')); }
static wstring stem(const wstring& name) { return name.substr(0, name.find_last_of(L'.')); }
static bool ends(const wstring& s, const wchar_t* end) {
    size_t n = wcslen(end);
    return s.size() > n && same(s.substr(s.size() - n), end);
}
static wstring lettersOf(const wstring& s) {  // "Crab Fight" and "crab-fight" are the same name
    wstring out;
    for (wchar_t c : lower(s))
        if (IsCharAlphaNumericW(c)) out += c;
    return out;
}

MyGames MyGames::load(const wstring& dataDir) {
    MyGames mine;
    string text;
    readFile(dataDir + L"\\my-games.txt", text);
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size());
        string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.compare(0, 4, "add=")) mine.added.push_back(wide(line.substr(4)));
        if (!line.compare(0, 5, "hide=")) mine.hidden.push_back(wide(line.substr(5)));
        at = end + 1;
    }
    return mine;
}

void MyGames::save(const wstring& dataDir) const {
    string text;
    for (const wstring& p : added) text += "add=" + narrow(p) + "\r\n";
    for (const wstring& p : hidden) text += "hide=" + narrow(p) + "\r\n";
    HANDLE f = CreateFileW((dataDir + L"\\my-games.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote;
    WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(f);
}

static void drop(std::vector<wstring>& all, const wstring& one) {
    all.erase(std::remove_if(all.begin(), all.end(), [&](const wstring& x) { return same(x, one); }), all.end());
}
void MyGames::add(const wstring& path) {
    drop(hidden, path);
    if (!has(added, path)) added.push_back(path);
}
void MyGames::hide(const wstring& path) {
    drop(added, path);
    if (!has(hidden, path)) hidden.push_back(path);
}

std::vector<wstring> gameDrives() {
    wchar_t windows[MAX_PATH] = L"C:";
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<wstring> roots = {wstring(windows, 2) + L"\\XboxGames"};
    DWORD drives = GetLogicalDrives();
    for (wchar_t d = L'A'; d <= L'Z'; d++) {
        wstring drive = wstring(1, d) + L":";
        if (drives >> (d - L'A') & 1 && towupper(windows[0]) != d && GetDriveTypeW((drive + L"\\").c_str()) == DRIVE_FIXED)
            roots.push_back(drive);
    }
    return roots;
}

// Value of an XML attribute in the first <tag ...>.
static string attribute(const string& xml, const char* tag, const char* name) {
    size_t at = xml.find(string("<") + tag + " ");
    if (at == string::npos) return "";
    string element = xml.substr(at, xml.find('>', at) - at);
    at = element.find(string(" ") + name + "=\"");
    if (at == string::npos) return "";
    at += strlen(name) + 3;
    return element.substr(at, element.find('"', at) - at);
}

// "Name_1.0_x64__hash" -> "Name_hash", for the installed package with this name.
static wstring packageFamily(const wstring& name) {
    HKEY key;
    if (name.empty() || RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages",
            0, KEY_READ, &key)) return L"";
    wstring found;
    wchar_t full[256];
    for (DWORD i = 0, size = 256; found.empty() && !RegEnumKeyExW(key, i, full, &size, nullptr, nullptr, nullptr, nullptr);
         i++, size = 256)
        if (same(wstring(full).substr(0, name.size() + 1), name + L"_"))
            found = name + wcsrchr(full, L'_');
    RegCloseKey(key);
    return found;
}

// A picture named after the game in data\covers replaces its cover.
static void useOwnCover(Game& g, const wstring& dataDir) {
    wstring name = g.title;
    for (wchar_t& c : name) if (wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    for (const wchar_t* type : {L".jpg", L".png"}) {
        wstring own = dataDir + L"\\covers\\" + name + type;
        if (isFile(own)) g.cover = own, g.icon = false;
    }
}

// BlueStacks lists the apps of each of its Android instances in AppCache.json.
void scanBlueStacks(Library& out, const wstring& dataDir, wstring engine, wstring program) {
    const wchar_t* key = L"SOFTWARE\\BlueStacks_nxt";
    if (engine.empty()) engine = registryText(HKEY_LOCAL_MACHINE, key, L"DataDir");
    if (program.empty()) program = registryText(HKEY_LOCAL_MACHINE, key, L"InstallDir");
    if (engine.empty() || program.empty()) return;
    for (wstring* folder : {&engine, &program})
        if (folder->back() != L'\\') *folder += L'\\';
    program += L"HD-Player.exe";
    if (!isFile(program)) return;

    // Both end up on a command line, so only plain names are accepted.
    auto plainName = [](const string& s) {
        return !s.empty() && s[0] != '-' && std::all_of(s.begin(), s.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("._-", c);
        });
    };
    static const char* const notGames[] = {
        "Art & Design", "Auto & Vehicles", "Beauty", "Books & Reference", "Business", "Comics", "Communication", "Dating",
        "Education", "Entertainment", "Events", "Finance", "Food & Drink", "Health & Fitness", "House & Home",
        "Libraries & Demo", "Lifestyle", "Maps & Navigation", "Medical", "Music & Audio", "News & Magazines", "Parenting",
        "Personalization", "Photography", "Productivity", "Shopping", "Social", "Tools", "Travel & Local",
        "Video Players & Editors", "Weather"};
    for (const wstring& instance : list(engine + L"*", true)) {
        const wstring cache = engine + instance + L"\\AppCache\\";
        Node apps = loadJson(cache + L"AppCache.json");
        for (const Node& a : apps.kids) {
            const string package = a["package"].value, name = narrow(instance), kind = a["category"].value;
            if (!plainName(package) || !plainName(name) || a["isHomeApp"].value == "true" ||
                std::any_of(std::begin(notGames), std::end(notGames), [&](const char* n) { return kind == n; })) continue;
            Game g;
            g.store = BLUESTACKS;
            g.id = "bluestacks-" + name + "-" + package;
            g.installed = true;
            g.title = wide(a["appLabel"] ? a["appLabel"].value : package);
            g.path = program;
            g.uri = "--instance " + name + " --cmd launchApp --package \"" + package + "\" --source desktop_shortcut";
            const wstring icon = cache + wide(package) + L".png";
            if (isFile(icon)) g.cover = icon, g.icon = true;
            useOwnCover(g, dataDir);
            out.games.push_back(std::move(g));
        }
    }
}

struct DriveSearch {
    std::vector<Game>& out;
    std::vector<wstring> skip;
    MyGames mine;
    wstring dataDir;

    void finish(Game g) {
        useOwnCover(g, dataDir);
        g.installed = true;
        for (const Game& o : out) if (o.id == g.id) return;
        out.push_back(std::move(g));
    }

    void local(const wstring& path, bool byHand) {
        if (!byHand && (has(mine.hidden, path) || has(skip, path))) return;
        Game g;
        g.store = LOCAL;
        g.path = path;
        g.id = "local-" + narrow(lower(path));
        g.title = stem(fileName(path));
        if (ends(path, L".html") || ends(path, L".htm")) {
            string page;
            readFile(path, page);
            size_t at = page.find("<title>"), end = page.find("</title>");
            string title = at != string::npos && end != string::npos && end > at + 7 ? page.substr(at + 7, end - at - 7) : "";
            for (size_t amp; (amp = title.find("&amp;")) != string::npos;) title.replace(amp, 5, "&");
            g.title = title.empty() ? fileName(parent(path)) : wide(title);
        }
        finish(std::move(g));
    }

    void xbox(const wstring& folder, const wstring& config) {
        string xml;
        if (!readFile(folder + L"\\" + config, xml)) return;
        const wstring family = packageFamily(wide(attribute(xml, "Identity", "Name")));
        const string app = attribute(xml, "Executable", "Id");
        if (family.empty() || app.empty()) return;  // files left behind by an uninstalled game
        Game g;
        g.store = XBOX;
        g.id = "xbox-" + narrow(family);
        g.title = same(fileName(folder), L"Content") ? fileName(parent(folder)) : fileName(folder);
        g.uri = "shell:AppsFolder\\" + narrow(family) + "!" + app;
        for (const char* image : {"SplashScreenImage", "Square480x480Logo", "Square150x150Logo"}) {
            wstring file = wide(attribute(xml, "ShellVisuals", image));
            std::replace(file.begin(), file.end(), L'/', L'\\');
            if (!file.empty() && isFile(folder + L"\\" + file)) { g.cover = folder + L"\\" + file; break; }
        }
        finish(std::move(g));
    }

    // Is this folder a game? If so, add it and do not look deeper.
    bool game(const wstring& folder, const std::vector<std::pair<wstring, uint64_t>>& files, const std::vector<wstring>& folders) {
        auto file = [&](const wstring& name) {
            return std::any_of(files.begin(), files.end(), [&](const std::pair<wstring, uint64_t>& f) { return same(f.first, name); });
        };
        for (const auto& f : files)
            if (same(f.first, L"MicrosoftGame.config")) return xbox(folder, f.first), true;

        const wstring name = fileName(folder);
        const bool engine = file(L"UnityPlayer.dll") || file(L"data.win") || file(L"love.dll") || file(L"nw.dll") ||
                            has(folders, L"renpy") || has(folders, L"Engine");
        wstring best;
        uint64_t size = 0;
        for (const auto& f : files) {
            if (!ends(f.first, L".exe")) continue;
            const wstring n = lettersOf(stem(f.first));
            if (std::any_of(std::begin(HELPERS), std::end(HELPERS), [&](const wchar_t* h) { return n.find(h) != wstring::npos; })) continue;
            const bool sure = file(stem(f.first) + L".pck") || has(folders, stem(f.first) + L"_Data") || n == lettersOf(name);
            if (sure) { best = f.first; break; }
            if (engine && f.second >= size) best = f.first, size = f.second;
        }
        if (!best.empty()) return local(folder + L"\\" + best, false), true;

        // A game made as a web page: it draws on a canvas and calls itself a game.
        if (file(L"index.html") && (file(L"game.js") || lower(name).find(L"game") != wstring::npos)) {
            string page;
            if (readFile(folder + L"\\index.html", page) && page.find("<canvas") != string::npos)
                return local(folder + L"\\index.html", false), true;
        }
        return false;
    }

    static const wchar_t* const HELPERS[7];

    void walk(const wstring& folder, int depth) {
        std::vector<std::pair<wstring, uint64_t>> files;
        std::vector<wstring> folders;
        WIN32_FIND_DATAW d;
        HANDLE h = FindFirstFileExW((folder + L"\\*").c_str(), (FINDEX_INFO_LEVELS)1 /* basic */, &d, FindExSearchNameMatch, nullptr, 2 /* large fetch */);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                files.emplace_back(d.cFileName, (uint64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow);
            else if (d.cFileName[0] != L'.' && d.cFileName[0] != L'$' && !(d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                folders.push_back(d.cFileName);
        } while (FindNextFileW(h, &d));
        FindClose(h);
        if (game(folder, files, folders) || !depth) return;
        std::vector<std::pair<wstring, uint64_t>>().swap(files);
        for (const wstring& name : folders) {
            static const wchar_t* const never[] = {
                L"System Volume Information", L"WindowsApps", L"WpSystem", L"Windows", L"steamapps", L"Redist", L"_CommonRedist",
                L"node_modules", L"site-packages", L"venv", L"__pycache__"};
            const wstring path = folder + L"\\" + name;
            if (std::none_of(std::begin(never), std::end(never), [&](const wchar_t* n) { return same(name, n); }) && !has(skip, path))
                walk(path, depth - 1);
        }
    }
};

const wchar_t* const DriveSearch::HELPERS[7] = {L"unins", L"setup", L"install", L"crash", L"redist", L"bootstrap", L"helper"};

void scanDrives(std::vector<Game>& out, const std::vector<wstring>& roots, std::vector<wstring> skip, const wstring& dataDir) {
    DriveSearch search{out, std::move(skip), MyGames::load(dataDir), dataDir};
    for (const wstring& path : search.mine.added)
        if (isFile(path)) search.local(path, true);
    for (const wstring& root : roots) search.walk(root, 5);
}

// ---------- launching ----------

wstring fillCommand(wstring command, const string& uri) {
    // The address comes from files on disk, so nothing that could break out of the argument is allowed.
    for (char c : uri)
        if (c <= ' ' || c == '"' || c == '\\' || (unsigned char)c > 126) return L"";
    size_t at = command.find(L"%1");
    if (at == wstring::npos) return L"";
    return command.replace(at, 2, wide(uri));
}

wstring launchCommand(const string& uri) {
    wstring scheme = wide(uri.substr(0, uri.find(':')));
    return fillCommand(registryText(HKEY_CLASSES_ROOT, (scheme + L"\\shell\\open\\command").c_str(), nullptr), uri);
}
