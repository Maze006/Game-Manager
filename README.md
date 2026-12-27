<img src="src/icon.png" width="128" alt="Game Library icon">

# Game Library

One small window with every game on this PC: Steam, Steam Family, Epic, Xbox, BlueStacks, and games you made or copied here yourself. Click a game to play it, or to install it if it is not on this PC.

It is a single native Windows program written in C++. It needs no browser, no Python and nothing installed.

## Download

**[Download GameLibrary.exe](https://github.com/Maze006/Game-Manager/releases/latest/download/GameLibrary.exe)**, put it in a folder of its own and open it. There is nothing to install. It keeps its settings in a `data` folder next to itself.

- Works on 64-bit Windows 10 and 11.
- The program isn't code-signed, so Windows may say it protected your PC. If you trust it, click **More info**, then **Run anyway**.
- To remove it, delete the folder.

## Use it

Open the program. Opening it again brings back the window that is already open.

- **Search:** just start typing.
- **Keyboard:** arrow keys and Enter pick and play. Ctrl+1 to Ctrl+5 switch tabs. F5 rescans.
- **Add game:** press the button, or drop a program, page or shortcut on the window.
- **Remove:** right-click a game you made or added. Its files are not touched.
- **Own cover:** put a `.jpg` or `.png` named exactly like the game in `data\covers`. This works for games under This PC.

## Where the games come from

- **Steam, Steam Family and Epic:** the files those apps already keep on this PC. No password or API key is needed, and Epic's sign-in files are never opened.
- **BlueStacks:** the app list BlueStacks 5 keeps for each of its instances. Apps that are not games are left out. They are under the This PC tab.
- **This PC:** every fixed drive except the Windows one is searched, five folders deep. It finds:
  - Xbox app games
  - games made with Unity, Unreal, Godot, GameMaker, Ren'Py, LÖVE or NW.js
  - programs named like their folder, such as `crab-fight\Crab Fight.exe`
  - web page games: an `index.html` with a canvas, next to a `game.js` or in a folder with "game" in its name

The library updates when the program opens and whenever you return to its window. New Steam and Epic purchases appear once Steam or Epic has been open to update its own files.

Covers come from local files. A missing one is downloaded once from Steam's or Epic's public image server.

## Build it

Needs MinGW g++.

    build.cmd         build Game Library.exe
    build.cmd test    run the checks first; no game is started

`"Game Library.exe" --dry-run` opens the window, but clicks only show what would start.

If a Steam or Epic update changes a file format, the window says what it could not read. The readers are in `src\library.cpp`; the window is `src\main.cpp`.
