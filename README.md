# Kazam: Horde Survival for Quake 2

Kazam is a single-player horde-survival mod for Quake 2 (3.21 source, C).
Enemies come at you in waves inside one locked arena on the first map,
base1 (load it with **Game > New Game** or the console command
`map base1`). You earn points for every hit and kill, and you spend
them between waves on guns, gun upgrades and perks. Survive 2 waves and then the Tank Commander boss
wave to win.

The weapons are re-themed after Call of Duty: Black Ops, and the point
system works like COD Zombies.

The mod is its own game folder, `kazam`, next to `baseq2`. It never
replaces or changes the stock game.

---

## Contents of this repo

| Path | What it is |
|------|------------|
| `kazam/gamex86.dll` | The built mod, ready to copy into your Quake 2 folder |
| `game/` | Mod source (the game DLL). The horde code is in `game/g_horde.c` |
| `quake2.vcxproj` | The 3.21 engine project (builds `release\quake2.exe`) |
| `readme.txt` | id Software's original source release notes |

---

## Requirements

- Windows.
- **Quake 2 on Steam.** Its `baseq2` pak files and `ref_gl.dll` are used.
- **Visual Studio** with the C++ desktop workload (for MSBuild).

> **Important:** the `quake2.exe` that Steam installs starts the 2023
> rerelease. The rerelease never loads `gamex86.dll` mods. You need the
> 3.21 engine built from this repo (step 2 below).

---

## Install

The steps use the default Steam path,
`C:\Program Files (x86)\Steam\steamapps\common\Quake 2`. Change it if your
Steam library is somewhere else. Run the commands in PowerShell from the
repo folder.

**1. Clone the repo.**

```powershell
git clone https://github.com/Buddah0/quake2-full.git
cd quake2-full
```

**2. Build the engine once.** The output is `release\quake2.exe`.

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" quake2.vcxproj /p:Configuration=Release /p:Platform=Win32
```

If your Visual Studio version or edition is different, change the MSBuild
path to match.

**3. Copy the mod folder into Quake 2.** This puts `kazam\gamex86.dll` next
to `baseq2`. Writing to Program Files may need an administrator PowerShell.

```powershell
Copy-Item -Recurse -Force kazam "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\"
```

**4. Make a desktop shortcut.**

| Field | Value |
|-------|-------|
| Target | `<repo folder>\release\quake2.exe +set game kazam` |
| Start in | `C:\Program Files (x86)\Steam\steamapps\common\Quake 2` |

"Start in" has to be the Quake 2 folder. Without it the engine can't find
`baseq2` or `ref_gl.dll`.

---

## Run

Double-click the shortcut. Or run it from PowerShell:

```powershell
Start-Process -FilePath "$PWD\release\quake2.exe" -ArgumentList '+set game kazam' -WorkingDirectory "C:\Program Files (x86)\Steam\steamapps\common\Quake 2"
```

From the main menu, choose **Game > New Game** and pick a difficulty. The
intro movie plays first (`ESC` skips it), then `base1` loads, which is
where the arena is. You can also open the console (`~`) and
type `map base1`.

---

## Rebuild the mod from source

Build only the game project:

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" game\game.vcxproj /p:Configuration=Release /p:Platform=Win32
```

The output is `game\release\gamex86.dll`. Copy it into Quake 2's `kazam`
folder. Also copy it into the repo's `kazam\` so the packaged copy stays
current:

```powershell
Copy-Item game\release\gamex86.dll "C:\Program Files (x86)\Steam\steamapps\common\Quake 2\kazam\gamex86.dll"
Copy-Item game\release\gamex86.dll kazam\gamex86.dll
```

Close Quake 2 before copying. Windows locks the DLL while the game runs.

---

## Controls

The mod sets these binds every time you spawn. It also turns always-run on.

| Key | Action |
|-----|--------|
| `1` | M1911 (pistol, you start with it) |
| `2` | Ithaca 37 (shotgun) |
| `3` | SPAS-12 (double-barrel shotgun) |
| `4` | MP5K (SMG) |
| `5` | M60 (LMG) |
| `6` | China Lake (grenade launcher) |
| `7` | M72 LAW (rocket launcher) |
| `8` | AK-47 |
| `9` | L96A1 (sniper) |
| `0` | M202 Flash |
| `G` | Frag Grenades |
| `E` | Open the shop (aim at the glowing pack, between waves) |
| `U` | Gun upgrades menu (between waves) |
| `P` | Perks menu (between waves) |
| `TAB` | Help screen |
| `R` | Inventory |
| `[` `]` or mouse wheel | Move up and down in a menu |
| `ENTER` | Buy the selected line |
| `ESC` | Close a menu or screen |

---

## How it plays

### Welcome and help screens
- A welcome screen explains the mod the first time a map loads after
  launch. Press `ESC` to start or `TAB` for help.
- The help screen (`TAB`) lists the goal and the shop, upgrade and perk
  keys.

### Waves
- The `base1` arena door is locked, the level exit never spawns, and the
  map's own monsters are removed.
- There's a 10-second countdown before every wave. It holds while any menu
  is open.
- Up to 8 monsters are alive at once, spawning about 1 second apart.

| Wave | Enemies |
|------|---------|
| 1 | 6 light soldiers |
| 2 | 8 light and regular soldiers |
| 3 (boss) | Tank Commander, plus 6 SS soldiers, infantry and gunners |

- Clear wave 3 to see **YOU SURVIVED ALL 3 WAVES!**
- If you die, it's **GAME OVER**. Press fire to restart a fresh run on
  the same map (points, weapons, upgrades and perks reset).

### Points
| Event | Points |
|-------|--------|
| Start of a run | 500 |
| Hit that doesn't kill | +75 |
| Kill | +100 |
| Tank Commander kill | +500 |

The HUD shows **WAVE**, **LEFT** (monsters left), **NEXT WAVE IN** and
**POINTS**. Owned perks are listed by name under POINTS.

### Shop (`E`)
A glowing ammo pack sits in the arena. Between waves, walk up to it, aim at
it and press `E`. The menu closes if you walk away.

| Item | Cost |
|------|------|
| Ithaca 37 | 500 |
| MP5K | 750 |
| SPAS-12 | 1000 |
| China Lake | 1000 |
| AK-47 | 1250 |
| M60 | 1250 |
| M72 LAW | 1500 |
| L96A1 | 1500 |
| M202 Flash | 2000 |
| Frag Grenades | 250 |

Buying a weapon you already own refills its ammo for **half price**. If
the ammo is already full, nothing is charged.

### Gun upgrade tree (`U`)
Three guns have 3 tiers each. Tiers cost **250 / 500 / 750** and must be
bought in order. You have to own the gun first.

| Gun | Tier 1 | Tier 2 | Tier 3 |
|-----|--------|--------|--------|
| M1911 | Hollow Points: 20 → 30 damage | Rapid Fire: faster fire rate | Explosive Rounds: bolts explode (40 splash damage) |
| Ithaca 37 | Tight Choke: half the spread | Buckshot: 18 pellets instead of 12 | Fast Pump: shorter pump between shots |
| MP5K | Heavy Rounds: 8 → 12 damage | Stabilizer: half the spread, no muzzle climb | Double Tap: 2 bullets per shot for the same ammo |

### Perks (`P`)
Perks are passive. They last until you die or the run restarts.

| Perk | Cost | Effect |
|------|------|--------|
| Last Chance | 500 | Instead of dying, get back up at 50 HP with 3 s of invincibility. Used up when it triggers; you can buy it again. |
| Quick Draw | 750 | +50% damage on everything you hit |
| Sleight of Hand | 750 | Weapon switch is 2x faster |
| Stamina Up | 1000 | Run speed 240 → 300 |
| Blood Oath | 2000 | 10 s of invincibility at the start of every wave |

---

## In-game test checklist

Start the mod with the shortcut, then **Game > New Game** (or `map base1`).

1. **Mod folder:** open the console (`~`) and type `game`. It should
   print `kazam`.
2. **Welcome screen:** the welcome text shows. `TAB` switches to the help
   screen, which lists E / U / P. `ESC` closes it and starts
   **Wave 1 in 10**.
3. **Weapons:** keys `1` to `0` and `G` select the Black Ops names. Only
   the M1911 is owned at the start.
4. **Arena:** the door in front of you stays shut and no stock monsters
   are around.
5. **Points:** POINTS starts at 500. Each hit that doesn't kill adds 75
   and each kill adds 100.
6. **Waves:** wave 1 has 6 light soldiers. "Wave 1 cleared!" is followed
   by a 10-second countdown and wave 2.
7. **Shop:** between waves, aim at the glowing pack and press `E`. Buy the
   Ithaca 37 for 500: points drop by 500 and `2` selects it. Fire a few
   shells, then buy it again: the ammo refills for 250.
8. **Shop limits:** pressing `E` at the pack during a wave prints "The
   shop opens between waves". Walking away closes the menu. Buying
   without enough points prints "Not enough points for ...". A refill
   with full ammo prints "... ammo is full" and costs nothing.
9. **Gun tree:** press `U`. Buy M1911 tier 1 (250); shots do more damage.
   Trying tier 3 before tier 2 prints "Buy tier 2 first". Trying an
   upgrade for a gun you don't own prints "Buy the ... from the shop first".
10. **Perks:** press `P` and buy Last Chance (500). Its name shows under
    POINTS. Let a monster kill you: you get back up at 50 HP and the perk
    disappears from the HUD.
11. **Other perks:** Quick Draw kills faster, Sleight of Hand switches
    weapons faster, Stamina Up moves you faster, and with Blood Oath you
    take no damage for the first 10 s of a wave.
12. **Boss:** wave 3 spawns the Tank Commander first. Killing it shows
    **BOSS DOWN! +500 points**. Clearing the wave shows
    **YOU SURVIVED ALL 3 WAVES!**
13. **Game over:** die without Last Chance. **GAME OVER** shows the wave
    you reached. Press fire: `base1` restarts with 500 points and no
    perks or upgrades.
