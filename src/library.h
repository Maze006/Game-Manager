// Finds the games on this PC: Steam, Steam Family, Epic, Xbox, BlueStacks, and loose ones such as games you made.
#pragma once
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

enum Store { STEAM, EPIC, XBOX, BLUESTACKS, LOCAL };

struct Game {
    std::string id;                 // "steam-550", "epic-Sugar", "xbox-...", "local-<path>"
    Store store = STEAM;
    bool installed = false;
    std::wstring title;
    std::wstring family;            // who shares it through Steam Family, empty if owned
    int minutes = 0;
    long long lastPlayed = 0;
    std::wstring cover;             // local image file, may be empty
    bool icon = false;              // the cover is a square app icon
    std::vector<std::string> urls;  // public images to fall back on
    std::string uri;                // address that starts or installs a store game; for BlueStacks, its arguments
    std::wstring path;              // file that starts a local or BlueStacks game

    bool operator==(const Game& o) const {
        return id == o.id && installed == o.installed && title == o.title && family == o.family &&
               minutes == o.minutes && lastPlayed == o.lastPlayed && cover == o.cover && uri == o.uri &&
               path == o.path;
    }
};

struct Library {
    std::vector<Game> games;
    std::vector<std::wstring> warnings;
    std::vector<std::wstring> folders;  // Epic install folders, which the drive search leaves alone
};

// Empty paths mean "find the real one".
void scanSteam(Library& out, std::wstring root = L"");
void scanEpic(Library& out, std::wstring root = L"");
void scanBlueStacks(Library& out, const std::wstring& dataDir, std::wstring engine = L"", std::wstring program = L"");

// Games that belong to no store: found on the drives, plus the user's own additions and removals.
struct MyGames {
    std::vector<std::wstring> added, hidden;
    static MyGames load(const std::wstring& dataDir);
    void save(const std::wstring& dataDir) const;
    void add(const std::wstring& path);
    void hide(const std::wstring& path);
};
std::vector<std::wstring> gameDrives();  // every fixed drive except the Windows one, plus XboxGames on the Windows drive
void scanDrives(std::vector<Game>& out, const std::vector<std::wstring>& roots, std::vector<std::wstring> skip,
                const std::wstring& dataDir);

// The command Windows has registered for an address such as steam://..., or empty.
std::wstring launchCommand(const std::string& uri);
std::wstring fillCommand(std::wstring command, const std::string& uri);

std::wstring wide(const std::string& utf8);
std::string narrow(const std::wstring& text);
std::string num(long long n);
bool isFile(const std::wstring& path);
bool isFolder(const std::wstring& path);

// ---- file formats, exposed for the tests ----

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// One tree type for text VDF, binary VDF and JSON. List items have empty keys.
struct Node {
    std::string key, value;
    std::vector<Node> kids;

    const Node& operator[](const char* name) const;  // ignores case; a missing key gives an empty node
    const Node& at(const std::string& name) const { return (*this)[name.c_str()]; }
    explicit operator bool() const { return !kids.empty() || !value.empty(); }
    long long number() const;
};

Node parseVdf(const std::string& text);
Node parseJson(const std::string& text);
std::map<unsigned, std::vector<unsigned>> parsePackages(const std::string& data);
std::map<unsigned, Node> parseAppinfo(const std::string& data);
std::map<unsigned, std::set<unsigned>> parseLicenses(const std::string& data, unsigned account);
std::string scramble(const std::string& data, unsigned account);  // its own inverse
long long parseTime(const std::string& iso);
