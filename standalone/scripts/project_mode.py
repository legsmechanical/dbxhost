"""project_mode.py — the ONE place that knows whether a project runs Move.

  move     MoveOriginal runs the session: Move's own instruments, tracks and
           screens are there.
  native   the stand-in runs it (src/native/): no Move process at all.

A project's mode is `<state>/mode.txt`, one word, beside its name tag
(project_name.py) and written the same way. It is inside the project's folder,
so a copy, an export and an import carry it without being told to.

⚠ NO TAG MEANS `move`, and so does a tag that cannot be read or is not one of
the two words. Every project made before this existed has none, and the rule
for those is that they always open with Move ("we can't anticipate what they
might be planning for move tracks"). It is also the safe direction to be wrong
in: Move can open any project, while a native session leaves a project's Move
instruments silent.

A native project keeps a normal Song.abl. Nothing plays it, but every verb that
lists, copies, repairs or exports a project finds it by that file.
"""
import os

import library_slots as sl
import project_name as pn
import state_subdir as ss

MODE_FILE = "mode.txt"
MOVE, NATIVE = "move", "native"
MODES = (MOVE, NATIVE)


def mode_of(project_dir):
    st = ss.state_subdir(project_dir)
    if st:
        try:
            with open(os.path.join(project_dir, st, MODE_FILE), encoding="utf-8") as f:
                m = f.read(32).strip()
            if m in MODES:
                return m
        except (OSError, UnicodeDecodeError):
            pass
    return MOVE


def set_mode(project_dir, mode):
    """Temp + fsync + rename + dir fsync, as the name tag is: a power cut leaves
    the old mode or the new one."""
    if mode not in MODES:
        raise ValueError("a project's mode is %s" % " or ".join(MODES))
    d = os.path.join(project_dir, ss.ensure_state_subdir(project_dir))
    os.makedirs(d, exist_ok=True)
    dst = os.path.join(d, MODE_FILE)
    tmp = dst + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(mode + "\n")
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, dst)
    pn._fsync_dir(d)
    return mode


def boot_host(library, index):
    """What the launcher needs to start the next host: (mode, slot id, song
    folder) for the project the boot index leads to, or None when it leads to
    no openable project. `index` is Move's currentSongIndex, a position in the
    library Move sees, which is the two slots."""
    if not 0 <= index < len(sl.SLOT_IDS):
        return None
    slot = sl.SLOT_IDS[index]
    d = os.path.join(library, slot)
    if not os.path.isdir(d) or ss.song_status(d):
        return None
    song = ss.song_folder(d)
    return (mode_of(d), slot, song) if song else None
