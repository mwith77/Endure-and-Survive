# Endure and Survive: Universal Mod Loader

Formerly TLOU Plugin Loader.

Loads mods into The Last of Us Part I and The Last of Us Part II on PC: plugins
written for it, other authors' `.asi` mods, `.psarc` archive mods and
loose-file mods, all from the game's `Mods` folder. The loader is
`endure_and_survive.asi`, an ordinary DLL with the `.asi` extension, which the
[Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
(`winmm.dll` beside the game executable) loads when the game starts. The game is
started normally, from Steam. No file of the game's own is changed.

Version 2.0.0, for The Last of Us Part I 1.1.5.0 and The Last of Us Part II
1.6.10721.105 (Steam), the versions the games' Options menus show. It needs a
processor with AVX, as both games do.

The built loader is in the ZIPs attached to this repository's releases, one per
game, and on Nexus Mods:
[The Last of Us Part I](https://www.nexusmods.com/thelastofuspart1/mods/226) and
[The Last of Us Part II](https://www.nexusmods.com/thelastofuspart2/mods/868).

## Installing

Each ZIP is laid out as it goes into the game folder, the folder that holds
`tlou-i.exe` or `tlou-ii.exe`:

    winmm.dll                  the Ultimate ASI Loader, beside the game executable
    endure_and_survive.asi     beside the game executable
    Mods\Endure and Survive - Universal Mod Loader\
                               the loader's own folder, which holds the Ultimate
                               ASI Loader's licence, Ultimate ASI Loader licence.txt

At its first start the loader writes `endure_and_survive.ini` and
`loadorder.txt` into its own folder where they are missing or empty, and adds
any setting a file lacks, so updating never resets them.

Each mod goes into `Mods`:

    Mods\<mod>\                a plugin or another author's .asi mod, each in a
                               folder of its own
    Mods\Loose Files\<mod>\    a loose-file mod, laid out as the game's
                               build\pc\main folder
    Mods\...\<name>.psarc      an archive mod, anywhere in Mods outside
                               Mods\Loose Files and any folder named disabled

## Updating from TLOU Plugin Loader v1.1.0

Delete `tlou_plugin_loader.asi` and `Ultimate ASI Loader licence.txt` beside the
game executable, then install as above; `winmm.dll` is the same file as
v1.1.0's. While both loaders are there, only the one loaded into the game first
runs; where that is the old one, the new loader's log says that the old TLOU
Plugin Loader is to be removed.

At its first start the loader moves its files from `Mods\Plugin Loader` into its
own folder: `loadorder.txt`, `hook_cache.ini`, and `tlou_plugin_loader.ini`,
renamed `endure_and_survive.ini`. A file already in the new folder is never
replaced, except an empty `loadorder.txt`, and a file that cannot be moved gets
one line in the log. The settings and the load order are kept; the old comment
lines at the top of both files are replaced with the current ones.
`tlou_plugin_loader.log` stays in `Mods\Plugin Loader`, which is no longer
searched for plugins and can then be deleted.

Plugins built for v1.1.0 keep working.

Two mods were renamed: Scene Skipper is now Let's Get On With It
(`lets_get_on_with_it.dll`), and Inventory and Pickups Modifier is now It Was
All Just Lying There (`it_was_all_just_lying_there.dll`). When
`tlou_plugin_loader.ini` is moved in, an old mod's `force_` key takes the new
DLL's name, unless the file already has a key for the new name. Where the new
DLL is in `Mods`:

- the old copy is not loaded, and the log names it as one that can be removed;
- where `loadorder.txt` names neither the new DLL nor its folder, the old one's
  line takes the new name;
- the old mod's pages are moved out of `Mods\Mod Menu Framework\Mod Menus` into
  the old mod's folder;
- Scene Skipper's settings, `Mods\Scene Skipper\scene_skipper.ini`, are carried
  over into `lets_get_on_with_it.ini` where that file does not exist yet, and
  the values Mod Menu Framework put aside for Scene Skipper are then copied to
  Let's Get On With It.

The old files keep what they held.

Updating from 1.0: delete `version.dll` beside the game executable and
`Mods\Plugin Loader\tlou_plugin_loader.dll`; a `Mods\loadorder.txt` is moved
into the loader's folder at the first start. A second copy of the loader in the
same game does nothing and says so in the log.

## Uninstalling

Uninstalling is deleting `endure_and_survive.asi` and the `Mods` folder (and
`winmm.dll` where no other mod uses it). The game then runs vanilla, and no save
depends on anything the loader added.

## Plugins

A plugin is a DLL written for the loader (see Writing a plugin). Once the
game's code is in place, the loader loads, from each folder directly under
`Mods` other than its own and `Mods\Loose Files`, the first DLL by file name and
every other DLL in it that exports `Init`, in the order `loadorder.txt` gives.
A first DLL that does not export `Init` stays loaded and does its own work. Any
other DLL without `Init`, such as a mod's own library, is left alone, and so is
a DLL without `Init` in a folder that holds an `.asi` mod, as that mod's own
library. A copy of the Ultimate ASI Loader, and a DLL named like one of Windows'
own DLLs or one the game loads, is passed over, with one line in the log.

A plugin whose `SupportsGame` answers 0 is not loaded unless
`force_<DLL file name> = 1` is set under `[overrides]` in
`endure_and_survive.ini`.

## Other authors' .asi mods

Every `.asi` file directly in a folder in `Mods` is loaded as the game starts,
before the game's own start-up, in `loadorder.txt`'s order, from up to 128
folders. A file is not loaded where a file of its name is already loaded, or
where it lies where the Ultimate ASI Loader loads it itself (the game's folder
and its `scripts`, `plugins` and `update` folders). Each file that cannot be
loaded gets one line in the log with Windows' reason, and one message names
them all; the game then goes on without them. An `.asi` file that exports
`Init` is also started as one of the loader's plugins, in the list's order.

The files these mods write stay in `Mods`. A hosted `.asi` mod's settings, logs
and any other file it writes beside the game are kept in its own folder in
`Mods`. It reads its own copy of a file where one exists, and otherwise the
game's, and a game file it changes is copied first, so the game's file stays as
it was. The game's programs and libraries (`.exe`, `.dll`, `.asi`, `.msi`) and a
few files the game and Steam need can be read but not written, deleted or
renamed, with one line in the log. Where Windows refuses what the loader needs
for this, a message asks whether to load the mods anyway, their files then
landing in the game's folder, or to close the game.

## Archive mods

Every `.psarc` file under `Mods`, outside `Mods\Loose Files` and any folder
named `disabled`, is mounted straight after the game mounts its first archive at
its start, in the order `loadorder.txt` gives. Where two archives hold the same
file, the one later in the list is used. An archive the game would refuse is not
mounted, and the log says why.

A plugin can name archives it requires (see Writing a plugin). Where one of them
is missing, lies only in a folder named `disabled`, will not be mounted, or has
files overwritten by an archive mounted after it, the plugin is not started, and
the log gives the reason.

## Loose-file mods

A folder in `Mods\Loose Files` laid out as the game's `build\pc\main` folder is
a mod. At the game's start its files are packed into an archive in the loader's
`disabled` folder, which is mounted in `loadorder.txt`'s order among the archive
mods; a folder is packed again only when its files have changed. A file
identical to the game's is left out, a file at the top of a mod's folder is used
only where the game's data folder holds a file of that name, and Vortex's
`__folder_managed_by_vortex` files are ignored. The loader mounts no archive
inside a loose-file mod, and writes one line in the log about it.

In The Last of Us Part II, the `movie1` folder of a loose-file mod
(`Mods\Loose Files\<mod>\movie1`) is served as it is. The movies it holds are
played in place of the game's, every other movie stays the game's, and where two
mods hold the same movie, the one later in `loadorder.txt` is played. No game
file is replaced.

## The Last of Us Part II with ND Mod Loader

While ND Mod Loader runs, it mounts the archives in `Mods`, in the order of
`MountOrder` in its `modloader.ini`, and the loader mounts none of them.
`MountOrder` and the archives in `loadorder.txt` are kept in the same order: a
change to either is copied into the other at the game's start and every 2
seconds while the game runs, and `MountOrder` names only the archives installed
in `Mods`. Where `MountOrder` names no archive, or `modloader.ini` is new, it
takes the order of `loadorder.txt`. The `modloader.ini` kept in step is the one
in ND Mod Loader's own folder in `Mods`, or the one in the game's folder where
ND Mod Loader is installed there. The last two lines of `loadorder.txt`, written
by the loader, record the order both held when they last matched.

The loader mounts the loose-file mods after all of ND Mod Loader's archives, and
Shared Edits last. ND Mod Loader's own search of `Mods` can mount an archive
inside a loose-file mod; the loader then writes nothing about it.

ND Mod Loader can itself be put in a folder in `Mods`: it is then loaded as an
`.asi` mod, and its `modloader.ini`, its log and its other files stay in that
folder.

## Shared Edits

What a hosted `.asi` mod writes into the game's data (`build\pc\main`) goes to
`Mods\Loose Files\Shared Edits`, into a copy made from the file the game would
read, and every hosted mod edits the same copy. Shared Edits is mounted last,
after every archive and loose-file mod. A mod cannot delete or rename a file the
game or an archive mod holds; such a request is refused with one line in the
log. A copy whose game file or source mod has changed or gone is moved to
`Mods\Endure and Survive - Universal Mod Loader\disabled\Set Aside` at the next
start, and one message names those copies.

When a hosted `.asi` mod writes into one of the game's `.psarc` archives, the
archive is not changed. The changes are kept in a file of their own in the
loader's folder, and each changed file inside the archive becomes a Shared Edits
copy. A change that cannot be turned into a copy (such as a write into the
middle of a compressed block, or a removed entry) gets one line in the log.

A Shared Edits file that a hosted `.asi` mod changes while the game runs reaches
the game at its next read of that file, without a restart. In one session up to
64 edited files reach the game this way in Part I, and up to 32 batches of
edits in Part II; later edits reach it at the next start, with one line in the
log. Where such an edit changes one of the script modules the game loads at its
start, the loader has the game load that module again.

Known issue: if the game is ended in the middle of a hosted `.asi` mod's write
into the game's data, an empty file can be left in
`Mods\Loose Files\Shared Edits`. Delete such a file before the next start.

## The Options menu's version line

While the loader runs, with or without
[Mod Menu Framework](https://github.com/mwith77/Mod-Menu-Framework), the line at
the bottom left of the Options menu reads, for example:

    VER 1.1.5.0  -  ENDURE AND SURVIVE v2.0.0

Plugins can add their own parts after it. The text lives only in the menu while
the game runs; it is written to no file and no save.

## Load order

`loadorder.txt`, in the loader's folder, is one list for every mod, one per
line, the first line loading first:

- an `.asi` mod, named by its folder in `Mods` or by the `.asi` file's name;
- a plugin, named by its DLL's file name; a line naming a mod folder places
  there all of that folder's plugins that have no line of their own, in
  file-name order;
- an archive, named by its file name alone, spelled exactly as the file is
  named, capitals included; archives of the same name in different folders
  share one place;
- a loose-file mod, named by its folder's name in `Mods\Loose Files`.

Names other than an archive's may be written in capitals or small letters. Each
kind loads in the order the list gives it. Archives and loose-file mods are one
kind, mounted in turn: where two of them hold the same file, the one later in
the list is used, but a loose file identical to the game's is never used. Shared
Edits is always used last, wherever its line stands.

A mod the loader loads that the list does not name is added to its end at the
start where it is found, before it loads; several of one kind added at one
start are added together, in alphabetical order. An empty file is written afresh
with the default list. Lines beginning with `;` or `#` are ignored.

## The loader's folder

`Mods\Endure and Survive - Universal Mod Loader` holds the loader's files:

| File | Contents |
| --- | --- |
| `endure_and_survive.ini` | The loader's settings (`[overrides]`). |
| `loadorder.txt` | The load order. |
| `endure_and_survive.log` | The log. |
| `hook_cache.ini` | Up to 64 game functions the hook finder found, so the next start does not search for them again. |
| `loose_files_record.ini` | The files of each loose-file mod as last packed, so a folder is packed again only when they change. |
| `shared_edits_record.ini` | Where each Shared Edits copy came from and which mod wrote it. |
| `<archive>_changes.bin` | The changes hosted `.asi` mods wrote into one of the game's archives. |
| `disabled\` | The archives packed from the loose-file mods, the files made for edits during play, and `Set Aside`. |
| `Ultimate ASI Loader licence.txt` | The Ultimate ASI Loader's licence, shipped with it. |

## Logs and crash reports

The loader keeps one log,
`Mods\Endure and Survive - Universal Mod Loader\endure_and_survive.log`, newest
line first, at most 1 MB (when it is full, the oldest lines are dropped), each
line with the date and time. It writes only failures, errors and crash reports,
and notes on mod files it leaves unused. Lines are tagged by subject, such as
`SETTINGS`, `LOAD ORDER`, `ARCHIVES`, `HOSTED`, `LOOSE FILES`, `SHARED EDITS`
and `LIVE EDITS`.

The loader writes crash reports for the game and every mod:

- `CRASH`: a fault that stops the game, or that stops it unless a guard in
  another module catches it.
- `ERROR`: a fault a guard catches, after which the game runs on; and a bounded
  call that refused its arguments, the loader's own or a plugin's.
- A fault at the same place is written once and then counted, with one line at
  10, 100, 1000 and so on.
- When the game stops itself on one of its own checks, one `CRASH` report gives
  the check's message, the function, source file and line, and the calls that
  led there, naming any mod among them. The game then stops and reports as it
  does without the loader. In Part I, such a stop that a guard in a plugin, a
  hosted mod or the loader catches is written as an `ERROR`, and the game runs
  on.
- In Part I, a breakpoint raised in a call made by a mod in `Mods` is written as
  other faults are, naming the mod and the place.
- A stack overflow is reported from a thread of the loader's own, not on the
  overflowed stack.

A report names the fault, its place and the calls that led to it in words, with
modules and hooks named; a place inside one of the loader's hooks is named by
the function hooked. A raw dump follows (the fault's code, its place as a module
and an offset, the address touched, the registers and the stack), for reading
with the map files. A crash inside a plugin's hook callback also reaches the
game's own crash report.

## Writing a plugin

A plugin is a DLL that exports:

    int  Init(LoaderHandle loader);          required
    int  SupportsGame(LoaderHandle loader);  optional, absent means yes

Define `TLOU_PLUGIN` before including `tlou_plugin_sdk.h`, which declares `Init`
as an export; `SupportsGame` is declared by the plugin, as
`extern "C" TLOU_PLUGIN_EXPORT int SupportsGame(LoaderHandle loader)`. Call
`loaderBind` from `Init` or `SupportsGame` before using any loader function the
header wraps; it answers how many of the loader's exports it found. The exports
added in v2.0.0 are optional: `loaderResolved("<export name>")` tells whether
the running loader has one. `Init` answers 1 when it succeeded; an answer of 0
is written to the log as a failure.

`Init` runs on the loader's own thread, once the game's code is in place, one
plugin after another in the load order. That thread is not one the game set up,
so it has no game allocator stack, the per-thread record the game's memory code
needs. Game code that needs one must not be called from `Init`: it must wait
until it runs on a game thread, for example in a hook's callback.

During `Init`, `loaderModFolder()` gives the full path of the plugin's own
folder; `loaderLogsFolder()`, `loaderConfigFolder()` and `loaderCacheFolder()`
give the same folder. The loader gives the next plugin its own folder in the
same text, so a plugin copies the path in `Init`. A mod keeps its ini, its log
and any cache in its own folder. `loaderPluginsFolder()` gives `Mods`, and
`loaderGameFolder()` the game's folder.

A folder may hold several plugins: its first DLL by file name and each other
DLL in it that exports `Init`, each with its own line in `loadorder.txt`.

A plugin names the archives it requires under `[pluginLoader]`, as
`requiredArchives = first.psarc, second.psarc`: file names separated by commas,
spelled exactly. The loader reads the key from the plugin's settings file,
`Mods\<mod>\<DLL file name without .dll>.ini`, or, where that file does not hold
it, from the default settings built into the DLL as the `RCDATA` resource
`DEFAULT_SETTINGS`.

### The API

The exports, by the wrappers in `tlou_plugin_sdk.h`:

| Wrapper | What it does |
| --- | --- |
| `loaderFindFunction(name, signature)` | Gives the address of a game function, found by its signature as the game's read-only data holds it, for example `void __cdecl ScriptManager::ListenerUpdate(void)`. The signature must be there exactly once and be referred to from exactly one function. `name` is the plugin's name for the function, used in the log and in `hook_cache.ini`. |
| `loaderHookFunction(name, signature, callback, user)` | Hooks the start of a function found the same way. |
| `loaderHookAddress(name, address, callback, user)` | Hooks a place in the game's code by its address. |
| `loaderHookRegister(registers, which)`, `loaderHookSetRegister(registers, which, value)` | Read and change, inside a callback, one of the game's registers at the hooked place; the game runs on with the values the callbacks leave. |
| `loaderHookTrampoline(name)` | Gives the address of the game's instructions the hook moved, followed by a jump back into the game; at a function's start, calling it runs the game's own function. |
| `loaderFindPattern(pattern)` | Gives the first place in the game's code holding a byte pattern, written as hexadecimal bytes separated by spaces, `??` matching any byte, for example `"48 8B 05 ?? ?? ?? ??"`. |
| `loaderPatch(address, bytes, size, expect)` | Writes bytes into the game; with `expect`, only where the bytes there are those expected. |
| `loaderOriginalBytes(address, length, out)` | Gives the game's own bytes beneath the loader's hooks and `loaderPatch`'s writes. |
| `loaderAllocNearGame(size)` | Gives executable memory near the game's code. |
| `loaderGameModuleBase()`, `loaderGameModuleSize()`, `loaderGameTextBase()`, `loaderGameTextSize()` | The game executable in memory, and its code section. |
| `loaderGameExeName()`, `loaderGameFileVersion(index)`, `loaderGameTimeDateStamp()`, `loaderGameCheckSum()` | Which game and build is running; `index` 0 to 3 gives the four numbers of the file version. |
| `loaderModFolder()`, `loaderLogsFolder()`, `loaderConfigFolder()`, `loaderCacheFolder()`, `loaderPluginsFolder()`, `loaderGameFolder()` | The folders above. |
| `loaderLog(plugin, format, ...)` | Writes a line, with the plugin's name, into the loader's log. |
| `loaderDescribeFault(pointers, plugin, during)` | As the filter of a plugin's own `__except`, given `GetExceptionInformation()`, writes the fault with the plugin's name and what it was doing; it answers `EXCEPTION_EXECUTE_HANDLER`. |
| `loaderWatchBadArguments(plugin)` | From then on, a call of the plugin's C runtime that refuses its arguments, such as a bounded call handed more than it can hold, is written as an `ERROR` naming the plugin, and the game runs on rather than ending. |
| `loaderPluginStarted(fileName)` | Answers 1 once the `Init` of the plugin of that DLL file name has returned, and 0 otherwise. |
| `loaderLiveEditsServed()`, `loaderLastLiveEdit()` | How many edits made during play have reached the game, and the path of the last one. |
| `loaderSetVersionTextPart(text)` | Sets the plugin's own part of the Options menu's version line (below). |

A callback is `void callback(void* registers, void* user)`; it runs before the
game's instructions at the hooked place, on the thread that reached it. The
registers are named `LOADER_REGISTER_RAX` to `LOADER_REGISTER_R15`, with
`LOADER_REGISTER_COUNT` (in v1.1.0 `LOADER_REG_RAX` to `LOADER_REG_R15` and
`LOADER_REG_COUNT`). The numbers are unchanged, so a plugin already built needs
nothing; a plugin's source that uses the old names needs the new ones to
compile against the new header.

A hook moves whole instructions, at least five bytes of them; a place whose
first instructions cannot be moved, such as a call or a conditional branch, is
refused, with one line in the log. A hooked place takes the callbacks of up to
128 plugins. A hook asked for at a function the loader already hooks joins that
hook, whatever name it was placed under, and every name it was asked under
answers `loaderHookTrampoline`; the loader keeps its own copy of each name.
Where another mod has already put its own jump at a place the loader hooks, the
loader's hook goes over it and both run, the loader's plugins first.

`loaderPatch` is refused, with one line, where its bytes fall inside the bytes
one of the loader's hooks moved, and where the bytes it is given cannot be read.
Hook refusals and the failure lines of `loaderFindPattern` and `loaderPatch`
name the plugin that asked and, where another hook is in the way, that hook and
the plugins that hold it.

`loaderSetVersionTextPart(text)` sets the plugin's part of the version line,
for example `"MY MOD v1.0.0"`, which the loader shows after its own, with two
spaces, a hyphen and two spaces in front. A part is up to 225 characters of
printable ASCII other than
`| < > & [ ]`. Each plugin has one part: a later call replaces it, and an empty
text removes it; a refused text also removes it, with one line in the log. The
parts follow the loader's in the plugins' load order. It answers 1 when the part
will be shown, and 0 otherwise. The loader tells which plugin called from the
call's return address, so a plugin that calls the export without
`tlou_plugin_sdk.h` must not make the call the last statement of a function.

## Files

| File | Contents |
| --- | --- |
| `endure_and_survive.cpp`, `endure_and_survive.rc` | The loader: loads the mods, owns every hook and writes crash reports. The `.rc` holds the version resource and builds in the default settings and load order. |
| `hook_finder.cpp`, `hook_finder.h` | Finds functions and hook sites in the game's code, by signature, byte pattern or instruction shape, and caches up to 64 of them in `Mods\Endure and Survive - Universal Mod Loader\hook_cache.ini`. |
| `hook_stub.asm` | The 256 stubs a hook jumps to, each keeping the game's registers, vector registers and flags, and the stand-ins through which the file calls of hosted `.asi` mods reach the loader. |
| `tlou_plugin_sdk.h` | The header a plugin includes. |
| `build_loader.bat` | Builds `endure_and_survive.asi`. |
| `endure_and_survive.ini` | The loader's default settings, built into the `.asi`. |
| `loadorder.txt` | The default load order, built into the `.asi`. |

## Building

From the x64 Native Tools Command Prompt for Visual Studio, which provides `cl`,
`ml64` and `rc`, run `build_loader.bat` in this folder. It builds
`endure_and_survive.asi` and `endure_and_survive.map`, which turns an offset in a
crash report's raw dump back into a function name.

## Licence

The loader is released under the MIT License (`LICENSE`). The Ultimate ASI
Loader, by ThirteenAG, is shipped unchanged in the release ZIPs under its own
MIT License, whose text the ZIPs carry as
`Mods\Endure and Survive - Universal Mod Loader\Ultimate ASI Loader licence.txt`.
