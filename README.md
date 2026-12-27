# Def Jam Access

A screen reader mod for Def Jam Recompiled, the PC port of Def Jam: Fight for NY. It lets blind players play the whole game with an Xbox controller.

It reads the game out loud through your screen reader (NVDA, JAWS, Narrator and others) or a Windows voice. It describes the cutscenes and the Blazin' moves, and it tells you what is happening in a fight.

[Download the latest version](https://github.com/RetroSanity/Def-Jam-Access/releases/latest)

## What it does

- **Menus and screens:** reads every menu, with descriptions. This covers Story, Battle, the crib, messages, the map with each venue's name and what it is, choosing opponents (with their style and stats), the gym (training, styles, moves, assigning moves), all four shops (with a short description of every item: clothes, haircuts and shaves, tattoos for each part of the body, and jewellery), the wardrobe, character creation with a short description of each look, the girlfriend choices, match summaries, rewards, saving and the pause menu.
- **Cutscenes:** every Story cutscene is audio described, timed around the spoken lines. The intro movies are described too. The game's text is read from its own files, so dialogue and tips use the game's words.
- **Fights:** all sounds are placed around you in 3D on headphones (Steam Audio). With more than one opponent, they follow only the one you are facing.
  - A Geiger-counter click that gets quicker as you get closer to your opponent.
  - A steady hum while he is close enough to punch or grab.
  - A "da-dum" when he throws a punch, kick or weapon swing that can reach you: block. When you are on the floor it warns of stomps and blows there, and block rolls you away.
  - A zip when he goes for a grab on you: let go of block and punch or kick at once to reverse it. It says "Reversed!" when you do, and "Grabbed." if he gets you.
  - A thud when you grab him.
  - A horn when he is beside something you can throw him into, such as a fence or a train.
  - It says who picks up, drops or loses a weapon. Press LB to hear the weapons around you, how far and which way.
  - It says when you are down, dazed, or thrown, and when you are knocked out.
  - Health at half and at 10 percent, for you, your partner and your opponents, and when anyone is in the danger zone.
  - When either Blazin' meter is ready, when someone goes Blazin', and a description of each Blazin' move and knockout.
  - In team fights it names your partner, and with several opponents it names each one and who you are targeting.
- **At the start of a fight:** who you are up against and where, and the venue's hazards, such as the trains at the subway station.
- **Tutorial:** in the Story tutorial, press the right stick (R3) to hear what to do next.
- **Practice mode:** opens EA's hidden developer menu, read out. Pick any fighters, venue and match type and fight.
- **Updates itself:** it checks for a new version each time the game starts.

## Requirements

- Windows 10 or 11, 64-bit
- [Def Jam Recompiled](https://github.com/vyanhursky/DefJamFFNY-recomp), the PC port by Vlad Yanhursky, set up and working. Get it from the [port's releases page](https://github.com/vyanhursky/DefJamFFNY-recomp/releases). The port needs your own copy of the USA Xbox version of Def Jam: Fight for NY: it builds the game on your computer from it. The game is not included here.
- An Xbox controller (or any controller the game sees as one)
- A screen reader is recommended; without one, a Windows voice is used
- The internet for installing and for the automatic updates

Def Jam Access was made with Def Jam Recompiled 1.3.2 and 1.3.4.

### Setting up the PC port with a screen reader

The port's own setup program does not work with screen readers. This mod's release includes **DefJamRecompiled-1.3.4-windows-x64-accessible.exe**, a build of the port's setup program and launcher that speaks through your screen reader. It needs the official program of the same version next to it:

1. Download DefJamRecompiled-1.3.4-windows-x64.exe from the [port's 1.3.4 release](https://github.com/vyanhursky/DefJamFFNY-recomp/releases/tag/v1.3.4).
2. Download DefJamRecompiled-1.3.4-windows-x64-accessible.exe from [this mod's latest release](https://github.com/RetroSanity/Def-Jam-Access/releases/latest), and put it in the same folder as the official program.
3. Run the accessible one and follow what it says. It uses the official program's setup files, builds the game from your Xbox copy, and installs itself as the launcher.

When Def Jam Recompiled updates itself to a new version, the official launcher replaces the talking one and the game is built into a new folder. Run Install Def Jam Access.bat again: it puts the mod into the new game and the talking launcher back, once there is a talking build for that version in this mod's releases.

## Installing

1. Download Def-Jam-Access.zip from the [latest release](https://github.com/RetroSanity/Def-Jam-Access/releases/latest) and unzip it anywhere, for example in Documents.
2. Close the game and Def Jam Recompiled if they are running. Run **Install Def Jam Access.bat**. It finds your copy of Def Jam Recompiled, from its usual place or its desktop and Start menu shortcuts, or asks you where it is. It then puts the newest version of the mod into the game. It also swaps Def Jam Recompiled's launcher for the talking one for your version, keeping the official one beside it. Your saves are not touched.
3. Start the game as usual. When the mod is running it says "Def Jam Access loaded."

## Controls

These work alongside the game's own controls:

| Button | What it does |
| --- | --- |
| Back, on the title screen or the main menu | The mod menu |
| Left stick press (L3) in a fight, or on Choose Opponent | Tips for the opponent and the venue |
| Left stick press (L3) anywhere else in Story | Your money, development points and fighting styles |
| Right stick press (R3) in a fight | How the fight stands: health and Blazin' meters, and if you are knocked out |
| Left shoulder (LB) in a fight | The weapons around you: what they are, how far and which way |
| Right stick press (R3) in the tutorial | What to do next |

In the mod menu, use up and down to move, left and right to change a setting, and A to choose. Press B or Back to close it. It has:

- The Geiger counter, the in-reach hum and its volume
- The block warning and the reverse warning (sound, or sound and a spoken word), and an option for the mod to counter grabs for you
- The grab thud
- Weapon callouts, the hazard horn, and saying who you are targeting
- 3D sound
- The sound effects volume
- Audio description
- Speech: your screen reader, a Windows voice, or a Windows natural voice, and the voice's speed
- The picture recorder (see Reporting a problem)
- Automatic updates
- A sound test
- The game's combo list and fighting tips (left and right to go through them)
- Practice mode
- Save a problem report

## Updating

- The mod updates itself when the game starts, and says so. You can turn this off in the mod menu.
- Def Jam Recompiled builds each new version of itself into a new folder, without the mod, and its update brings back the official launcher. After the PC port updates, run Install Def Jam Access.bat again. The installer leaves a copy of itself in a "Def Jam Access" folder inside Def Jam Recompiled's folder for this.

## Uninstalling

Run Uninstall Def Jam Access.bat. It takes the mod out of every copy of the game and puts the official launcher back. Your saves and the game itself are not touched.

## Reporting a problem

1. When something goes wrong, go back to the title screen or the main menu, press Back for the mod menu, and choose **Save a problem report** (second from the bottom). If the game closed or crashed, start it again and do this straight away: the report also holds the run before.
2. It saves **Def Jam Access report.txt** on your desktop. It holds the mod's version, your mod menu settings and the mod's log, which lists what the mod read out and what happened in the game.
3. Open [Issues](https://github.com/RetroSanity/Def-Jam-Access/issues), choose New issue, say what you were doing and what went wrong, and attach the report.

The report includes the path of the game's folder on your computer, which has your Windows user name in it.

To ask for a new description of a cutscene or a Blazin' move, turn on the picture recorder in the mod menu. It keeps pictures of each cutscene and Blazin' move in the access\captures folder.

## Credits and licences

- [Def Jam Recompiled](https://github.com/vyanhursky/DefJamFFNY-recomp) by Vlad Yanhursky and its contributors, the PC port this mod is for (MIT licence). The accessible setup program in the releases is that port's own setup and launcher, with screen reader speech added.
- [Prism](https://github.com/ethindp/prism) by Ethin Probst, for screen reader and Windows voice speech (prism.dll, MPL 2.0)
- [Steam Audio](https://valvesoftware.github.io/steam-audio/) by Valve, for the 3D sound (phonon.dll, Apache 2.0)
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD 2-clause)
- [stb_image_write](https://github.com/nothings/stb) by Sean Barrett (public domain)

Their licences are in the access\licences folder of the download. The mod's own code is under the MIT licence (LICENSE). Its source is in the source folder.

Def Jam: Fight for NY belongs to Electronic Arts and Def Jam. This is a fan-made accessibility project. It contains no game code, graphics, sound or video. So that it can read the game, the mod carries text taken from the game's files: the menu text, subtitles, tips and combo lists.
