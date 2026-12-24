Small Python tools used to pull the mod's text out of the game's own files (data\extracted in the
PC port's folder):
  viv.py      lists and reads the game's .viv archives (BIGF/BIG4)
  refpack.py  unpacks EA RefPack-compressed entries
  loc.py      reads the string table (misc.viv, cmusen.loc): strings.txt
The subtitles (subtitle.viv) give dialogue.txt, ai.viv's combo database gives combos.txt, and the
loading screen tips (TIPS_*) give tips.txt and fighting_tips.txt.
