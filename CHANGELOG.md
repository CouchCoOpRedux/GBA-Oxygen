# Changelog

## Beta 1

- **Save backup is Oxygen's own setting** (Settings > Save backup: On boot or Ask first),
  kept in `SD:/OxygenUI/settings.txt`. The official kernel's own setting in the flash is
  left alone, so going back to it changes nothing.
- **Mode B** still shows the official kernel's setting; change it in the official menu.
- **Quieter `boot.txt`:** the step-by-step power-on log used to hunt a freeze in alpha 6.5
  is gone (no freeze since). Installs, checks, repairs, saves, flash writes and errors are
  still logged.
- The unused firmware demo screen is removed from the source.

## New in alpha 7.4

- **Avoid memory** (Settings): None, Lower 64 MB or Upper 64 MB. The cart's flash is two 64 MB
  chips; with one picked, installs never go there. Games already there stay and play, and the
  Check still covers them. The write screen's "MB left" counts only where installs can go, and
  when nothing fits the message says Avoid memory is on.
- **Official kernel > Prepare warns about gaps.** The official 1.04 menu reads the game list
  only up to the first gap between games. When there's a gap, Prepare says where it is and how
  many games its menu will show, and that you can play and save there but not install or
  delete (it would write over the hidden games).
- **Launch animation:** the pause is half as long (about 0.4 s).
- **Help** has nine pages: Library, Installed, Browser, General, then Saves, Cart health,
  Surface test, Avoid memory and Official kernel.
- Since 7.2/7.3: the launch plays from the Library too; long messages wrap onto two lines; the
  "biggest gap" figure counts only where a game can start (256 KB steps).

## New in alpha 7

- **Install anywhere.**
  - A game goes in the first place it fits, lowest address first, so the lower 64 MB fills
    first. That can be a gap a deleted game left, or after the last game.
  - It still starts on a 256 KB boundary and takes its size rounded up to 256 KB, as the
    official kernel's games do, and steps over known bad blocks.
  - The write screen says where it goes ("Goes at 56 MB") and how much room is left on the
    whole cart afterwards.
  - When nothing fits: "No room: the biggest gap is N MB".
- **Delete any game** (Installed > Select > Delete from cart).
  - Its entry comes off the game list and its first block is erased (the official way),
    and its place becomes a gap for the next game that fits.
  - Its save in `SAVER` stays, and so does any other game.
- **The game list is kept in address order**, whatever order games were installed in.
  - The official 1.04 menu still lists and starts every game. It always adds a new game
    after the last one in its list, so with the list in order it can never write over one.
  - It can't delete a game in the middle; only Oxygen can.
- **Surface test** (Settings > Surface test). For a new cart, or once in a while.
  - Every empty 128 KB block (not a game, not already known bad) is erased once, written
    with a test pattern, and read back at the cart's speed and at game speed.
  - When all are done, they're all read once more, to catch any that lost what was written
    in those minutes.
  - Each block gets a grade on a grid (40 blocks = 5 MB a row, with the 64 MB line marked):
    - **clean**;
    - **pulse**: a bit needed the second pulse;
    - **shaky**: it read wrong once, or at game speed;
    - **bad**: it failed, and goes on the bad-block list so games skip it.
  - B stops it after the block it's on.
  - The report goes to `SD:/OxygenUI/surface.txt`: the counts, and a map (one line per 8 MB,
    `.` clean, `+` pulse, `~` shaky, `X` bad, `G` game, `B` already known bad). A summary goes
    in boot.txt.
  - It costs one erase per empty block and never touches the games, the game list or the
    save note. It doesn't make the flash stronger; it finds the weak places before a game
    does.

## New in alpha 6.5

- **The game list and the save note get a new place each time, not an erase each time.**
  - These are the two places the official kernel erases over and over (journal.c). They
    can't move, and the game list's sector was the weakest spot in your logs.
  - **Game list** (0x7A0000):
    - There's room for 15 copies, plus a status word for each.
    - A change writes the new list into the next blank copy and reads it back. Only then
      is it marked as the one in use, and the old one marked old.
    - The sector is erased only when all 15 are used: 1 erase per 15 installs/deletes
      instead of 1 each.
    - A power cut at any point leaves the old list or the new one. The exception is a cut
      during the erase itself, once every 15 changes, which is the official kernel's risk
      on every change.
  - **Save note** (0x780000):
    - There are 256 slots. A new note goes into the first blank one, and clearing it
      after the backup programs it to zeros (the official "cleared").
    - The sector is erased once every 256 play sessions, instead of twice per session.
    - The note is written with its "a game was played" mark last, so one cut short by the
      power is never taken for a real one.
  - Tested on the computer with a pretend flash (it only turns 1s into 0s, and an erase
    sets everything back to 1):
    - 100 game-list changes: 6 erases.
    - 1,000 play sessions: 3 erases (the official way: 2,000).
    - Power cut at every step: about 25,000 game-list cases and 10,000 save-note cases. No
      case ever came back with a mixed-up list or a half-written note.
- **Settings > Official kernel: Prepare.**
  - Before you go back to the official kernel, this puts the game list and any save note
    back at the start of their sectors, where it looks (two erases).
  - The row says "Ready" when there's nothing to move.
  - Without this, the official kernel shows an empty game list. The games are still on the
    cart: Oxygen, or a Prepare, brings them back. It also wouldn't see a save note in a
    later slot. So after playing, turn the cart on once with Oxygen (the save gets backed
    up) before you switch.
- **Check screen:** the line now moves along each game as it's checked, and to each block as
  it's repaired.
- `boot.txt` says which slot the game list is read from and written to, and whether a
  change needed an erase.

## New in alpha 6.4

- **A second pulse instead of a lost block.**
  - When a piece of a game doesn't read back right after writing, Oxygen programs again
    only the words that came out wrong (one word at a time, up to 3 tries). There's no
    erase.
  - Only if that can't fix it is the block erased and written again. Only if that fails
    too is the block marked bad and the game moved.
  - The game table already worked this way (6.2).
  - Delete and Erase all also try an erase twice before calling a block bad.
- **Install records.** Every game written from now on gets
  `SD:/OxygenUI/installed/<page>.txt`.
  - It's the game exactly as it was written, add-ons, cheats and patches included: a
    fingerprint of each 128 KB block.
  - Cart health's check compares a game with its record. That's exact, needs no ROM, and
    can't be confused by add-ons. Games written before 6.4 are still checked against their
    ROMs.
  - Deleting a game (or Erase all) removes its record.
- **The check tells real differences from shaky reads.**
  - A block that reads wrong, and the same wrong way a second time, **differs**. It's
    marked bad.
  - A block that reads wrong once but differently, or right, the second time, or wrong only
    at game speed, **reads unsteadily**. It's shown in the list but not marked.
- **Repair** (Cart health, after a check: A).
  - Every block that differed or read unsteadily is erased and written again where it is,
    from the game's ROM on the SD card. No game has to be deleted.
  - Before anything is erased, the block is rebuilt from the ROM and compared:
    - with the install record, it must match exactly;
    - without one, it must match the cart except for a few words (at most 64), or the
      cart must be blank there (a repair cut short).
    - If not, the block is left alone and the reason is shown.
  - The game's first block and the block holding its add-on aren't repaired.
  - A repaired block comes off the bad-block list.
- **Fixed: the check could overrun its log line** (6.3) and then read past the end of a
  game. That was the strange "block 306" line in Sonic.
- **More in `boot.txt`:**
  - for each game checked: its page, whether it has a record, its sizes;
  - for each install: how many pieces needed a second pulse and how many blocks were
    tried again.

## New in alpha 6.3

- **`nor-health.txt` is written again.**
  - In 6.0 and 6.1 its first line didn't fit the menu's buffer, so the file came out empty
    and no bad block was ever kept.
  - The 6.1 test's marks were therefore all forgotten at the next power-on. Nothing old is
    held against the cart.
- **A failed block gets a second chance.**
  - When a block doesn't erase blank or doesn't read back after programming, Oxygen erases
    it and writes it again from its start.
  - Only a second failure in the same block marks it bad and moves the game.
- **Failures say what they were.** `boot.txt` now logs:
  - whether a block's erase or its program failed;
  - how many words were off;
  - the first wrong word (where it is, what was wanted, what was read).
- **The check reads a difference twice.**
  - When a block differs from the ROM, it's read again at the same speed.
  - If the second read matches the ROM, the block only "reads unsteadily". If the
    difference is still there, it's marked bad.
  - The first few differences per game are logged: where they are in the ROM, the ROM's
    word, and both reads, in hex.
  - That shows whether a difference is a real bad cell, a misread, or something Oxygen got
    wrong itself.

---

# Oxygen alpha 6.2

Air Menu is now **Oxygen**. The version numbers carry on, so this is alpha 6.2. It
includes everything in alpha 6 and 6.1 (below). Older sections of this file say
`SD:/AIRMENU/`; that folder is now `SD:/OxygenUI/`.

## New in alpha 6.2

- **The new name** is on the boot screen, Settings > About, `boot.txt` and the files the
  menu writes. The kernel files are now `oxygen-alpha6.2-for-3-1.04.bin` and
  `oxygen-alpha6.2-for-5-1.06.bin`.
- **SD:/AIRMENU becomes SD:/OxygenUI.**
  - The first power-on renames the folder, so the Library, cheat picks, labels, the label
    cache and `nor-health.txt` all come along. `boot.txt` logs `SD:/AIRMENU renamed to
    /OxygenUI`.
  - Saves stay in `SD:/SAVER/` as before.
  - The half-size label cache is made again once, because label paths changed. Expect a
    few seconds of "Preparing" the first time.
  - The SD Prep page (now **Oxygen SD Prep**) writes into `OxygenUI/`. If a card still has
    only `AIRMENU/`, it writes there instead, so the menu's first-power-on rename takes
    everything with it.
- **Gentler game-table writes.** When the game-table sector doesn't read back right after
  a write, only the words that came out wrong are programmed again, without another
  erase.
  - That's tried up to 3 times. Only if it still isn't right is the sector erased and
    written once more, as before.
  - Fewer erases of the sector that can't be moved. `boot.txt` shows each attempt.
- **No more `library.txt` rewrite at every power-on.**
  - A ROM with no game code in its header (`nanoloop`) was being read again at every
    power-on, which made the menu save `library.txt` each time. It's now remembered.
  - The menu also skips writing any of its files when the card already has exactly that
    content.

## New in alpha 6.1

- **Text reader.** In the Browser, press A on a `.txt`, `.cht`, `.ini`, `.log`, `.md`,
  `.cfg`, `.nfo` or `.csv` file (Select > Read also works).
  - Up / Down scrolls a line (hold to go faster). Left / Right or L / R turn a page.
    Select jumps to the start or the end. B goes back to the Browser.
  - Long lines wrap at spaces. The bottom right shows where you are (`27 / 326`).
  - The file stays on the SD card while you read, so big files open too (about 900 KB of
    text). `boot.txt`, `library.txt` and `nor-health.txt` can all be read on the GBA.
  - The font is ASCII only. Curly quotes, dashes, full-width punctuation and accented
    letters show as their plain look-alikes; anything else shows as `?`. The cheat pack's
    own Chinese `.cht` files will mostly be `?`. Your English ones read fine.
- **Cut, Copy, Paste, Rename, New folder and Delete now change the SD card** (Browser >
  Select).
  - Cut or Copy, open another folder, then Select > Paste. The bottom row shows what's
    waiting to be pasted.
  - Moving (Cut) is instant, even for a folder.
  - Copying shows its progress, and **B stops it**. A copy is written as `<name>.part`
    and only gets its real name once it's complete. A stopped or failed copy (for
    example, a full card) is deleted, and nothing else is touched.
  - **Name already used:** pasting where the name is taken asks you to pick:
    - **Give it a new name**: the keyboard opens with the first free `Name (2)` ready.
    - **Replace the one here**: deletes the old one, then puts yours in its place. For a
      copy, the old one is only deleted after the new copy is complete.

    Replace isn't offered when it would replace the thing with itself, a folder it's
    inside, or a folder with a file (or a file with a folder).
  - Delete removes a folder and everything in it.
  - The root's `AIRMENU` and `SAVER` folders can't be cut, renamed or deleted from here.
    They can still be copied, and the files inside them can be changed.
  - **The Library follows your changes.** A renamed or moved ROM or Library folder keeps
    its place in the Library, and `library.txt` is updated. A deleted ROM leaves the
    Library. A renamed game's title updates at the next power-on.
- **Keyboard:** names can be up to 150 characters long, so renaming a long ROM name no
  longer cuts it short. Holding B keeps erasing.

Notes:
- A game already on the cart keeps the name it was written with, and so does its save in
  `SAVER`. Renaming its ROM on the SD card doesn't touch either. Cart health's check will
  say "No ROM on SD" for it until the names match again.
- This is the first time the menu writes outside `SD:/AIRMENU/` and `SD:/SAVER/`, and it
  only does so when you pick one of these actions.

## Fixes after alpha 5 on the cart

- **In-game reset** (L+R+Start): the add-on now switches to supervisor mode on the BIOS's
  own stack before calling the BIOS, clears IWRAM itself, and asks the BIOS for the same
  reset as the official add-on (0xFC). Alpha 5 called the BIOS from inside the interrupt
  on whatever stack the game had set, and had the BIOS clear IWRAM: Mario Kart Super
  Circuit went to a white screen there (Pokemon FireRed was fine). Games already written
  with alpha 5's add-on keep the old one until they're written again.
- **Installed games' version:** the cart's game table has a game's code but not its
  version, so installed games showed version "not known", and saving library.txt then
  stored that. Their headers are read again once. This is why FireRed v1.1 got the v1.0
  cheat file (1636) instead of 1695, and why picks were saved as `AMKE.txt` (now
  `AMKE-0.txt`; the old name is still read).
- **Game table writes** (and the other info sectors): if the read-back doesn't match, the
  menu logs how many words differ and the first one, and writes once more. Alpha 5's
  failed delete was such a read-back.
- The cheat picker logs the game's code and version and each candidate file's score.

# Air Menu alpha 5

## New in alpha 5

- **Write to NOR with add-ons** (Library > Select). The game gets the official kernel's
  kind of add-on (GBApatch.c's way):
  - **Reset:** L+R+Start in the game goes back to the Air Menu, which then backs up the
    save as usual. On by default; Select > Reset turns it off for a game.
  - **Cheats:** the cheats picked in Select > Cheats are written into the game each frame.
    They start on; **L+R+Select** in the game turns them off and on.
  The add-on goes in the unused fill at the end of the ROM (or just after it). The game's
  first instruction jumps to it, and the game's own interrupt-handler address is moved
  one word over so the add-on can run first. If a ROM has no room, or doesn't start the
  usual way, the menu says so and writes nothing. Differences from the official one: a
  key combo acts once per press (the official one flickers while held), cheats start on,
  cheat bytes are packed (about 4.5 KB of cheat data fits), and the reset uses the cart's
  default timing and clears the BIOS restart flag.
  Installed shows Reset / Cheat Yes for games written this way. Changing add-ons on a game
  already on the cart ("Reset & cheats" in Installed) is greyed out for now: it means
  writing the game again.
- **Cheat picker** (Library > Select > Cheats). Reads the game's `.cht` file:
  1. `SD:/AIRMENU/cheats/NNNN.cht` (your fixed or translated copies)
  2. `SD:/CHEAT/<ROM name>.cht`
  3. `SD:/CHEAT/Eng/<range>/NNNN.cht`, NNNN from `SD:/CHEAT/GameID2cht.bin` by game code.
     When a code has several numbers, the one whose `Name=` fits the ROM's version and
     region is taken (Ruby v1.1 gets 2006, not 0907).
  A on a plain cheat turns it on or off; a cheat with several values opens its list.
  Left turns a cheat off; L / R page. Names it can't show are "Cheat 12 (untranslated)".
  Picks are kept in `SD:/AIRMENU/cheats/on/<code>-<version>.txt`, by name.
- **Faster labels at power-on:** the labels pass's results are kept in
  `SD:/AIRMENU/cache/labels.txt` with a fingerprint of the labels folder. While the folder
  and the games are the same, power-on reads the folder's entries only to check the
  fingerprint, and skips matching every label (the slow part: about 1.1 of your 1.65 s).
  Adding, removing or changing a label, or a new game, matches again once.
- **boot.txt keeps the history:** each power-on is added to the end, with games started,
  writes and erases. Past 64 KB it becomes `boot-old.txt` and a new `boot.txt` starts.
- Writing to NOR shows sizes under 1 MB properly ("0.5 / 0.5 MB").

