# Changelog

All notable changes to dAVEBOx are documented here.

Format follows [Keep a Changelog](https://keepachangelog.com). Add entries to
`[Unreleased]` as user-facing changes land; `scripts/cut_release.sh` finalizes
the section into a versioned heading at release time.

## [Unreleased]

### Added
- **Record clips to the song**: in Session View, [Shift] + [Record] asks RECORD CLIPS TO SONG?
  (Layer or Overwrite), then writes what you play into the song: each Session clip as a link from
  where it is, each launch a new region. It starts at the song's next step, the next bar, or after a
  count-in; [Shift] + [Record] again or stopping the transport ends it (one pass with the song loop on). One [Undo]
  takes it back. In Track View, [Shift] + [Record] is still Step Record.
- **Global macros**: Session View's bank map has a MACROS pad. Its eight knobs can drive
  parameters on any track, on the Master FX and on the Send FX (and a Send's Return). A track's
  parameters record into that track's clip, as its own macros do, and one knob can record on several
  tracks with one [Undo]; the screen names the track or bus of the parameter you touch.
- **Bake clip and Resample clip work on a region's own copy**: in the region clip editor, [Sample]
  bakes or resamples a unique region's clip as the song plays it, exactly as long as the region.
  Echoes past the region's end are kept and play on into what follows. On an Audio track, Bake clip
  records the copy into a new sample in its place. No other region changes, and [Undo] takes it
  back.
- **Audio tracks record into a region's own copy**: in the region clip editor, [Record] on an Audio
  track records the input over one pass of the region, from its top: the first sound in an empty
  copy, or a layer (or Replace) over what it plays. While the song plays, the take waits for the
  region to come around. Only that region changes, and one [Undo] takes it back.
- **SnapMorph for the whole set**: a global macro can travel between two or more of Session View's
  sound snapshots, moving every track's instrument, effects and levels, the Master and Send effects
  and the Sends' Returns together. Save a snapshot again for its Master and Send effects to take
  part. It plays live and is not recorded.
- **Song Mode**: [Shift] + [Note/Session] opens a song arranged on a timeline. The steps are the
  timeline, zoomed from a quarter note to 8 bars a step, and the screen draws the page they show,
  paging and zooming with them: each region's name, a row per track, the selected track marked
  (and named in the header) and the song loop as a line under the steps. The pads keep playing
  the selected track. Hold a step and tap Session clips (or a
  scene's side button) to make a region there; a region links its clips, so editing a clip in
  Session changes the song too: clearing such a clip (an Audio clip after REMOVE SAMPLE), pasting
  or capturing over it, or cutting it to another track asks first (IN SONG: 2 REGIONS, press
  again), and a cut on the same track takes the song's links with it (a link to an empty clip is drawn as an outline, and a held region
  with one says EMPTY in the header). Hold an empty step and tap a later one for an empty unique region
  to fill; Edit region clips there gives any track an empty clip as long as the region. While you
  hold a region's step the pads show what is in it: tap a linked region's blinking clip, or a unique
  region's blinking pad on the top row, to take that track out (a unique region's track, or a region's last one, asks first: tap the same pad again). On a unique region's step, [Note/Session] shows the Session clips to copy in: a tap copies a clip, a side button a row, and replacing a track's clip there takes a second tap (the screen says so); the unique region's menu names both at the bottom (≡ COPY IN, PAD TAKE OUT). Play from the song start, the loop start or a held step (while the song plays, a held step's jump waits for the Launch setting; [Shift] + [Play] jumps at once), and loop
  part of the song: hold [Loop] and tap the first and last steps (pages between them are fine),
  or hold a region's step and press [Loop]; the steps inside the loop and the [Loop] button blink,
  and the header says LOOP. Regions show on the steps in their own color (unique white, linked green, or
  one you choose from the region's menu), bright on the step where a region starts and much darker where it continues. Hold a region's step to open its menu (Edit region clips,
  Split here, Insert..., Merge previous, Merge next, Delete, Make unique, Color), or hold it and tap a later step to change its
  length. Edit region clips opens the selected track's clip in that region in Track View (asking
  first when it is a linked Session clip); its header names the region (U3, S1 LINKED) and the
  row under the track numbers shows what each track plays there. In Song Mode the screen has a
  frame, the header running edge to edge with a line down each side, and [Note/Session] is lit
  full. [Play] there loops the region, and leaving the editor while it plays keeps the song playing; in a linked region its track buttons switch the region to a different Session clip for that track, an empty one too, which then starts as long as the region (the screen asks first; press the same button again to switch). [Record] there
  overdubs the clip while the region loops (a count-in from stopped, a punch-in while playing), and
  [Shift] + [Record] there is Step Record, as in Track View;
  a take never runs past the region, and merging regions first lets you record across them. Make
  unique gives every track in a region its own copy, written out as it plays (you hear no
  change); it works with the transport stopped, and while it runs the screen says MAKING UNIQUE
  and every control waits. Split here keeps a linked region's two parts linked, the second carrying on in its clips where
  the first left off. A unique region made longer repeats what it held, and each part a split, an
  insert or a paste leaves of one repeats only its own stretch, on Audio tracks too. [Delete] + a step
  deletes a region, and asks whether to close the gap it leaves. [Copy] + a region's step, then a
  step, pastes it there ([Shift] cuts), asking whether to overwrite or extend when it would land on
  another region. Merge previous and Merge next in a region's menu join it with the region before
  or after it into one unique region that keeps its play effects live, like any unique
  region (a setting a later region plays differently becomes automation at its start; a Slicer's
  REMIX is written into the notes; a track whose regions differ in a setting automation cannot
  carry — a drum lane's effects, SEQ ARP's step pattern, a random mode — has its effects written
  into the notes instead). On an Audio track the regions' audio is then rendered into one new
  sample, exactly as long as the region, so its clip can be edited like any other: faster than
  real time where it can be, otherwise in real time with RENDERING AUDIO and how far it is on
  the screen ([Back] cancels, and the region keeps its regions' audio as separate parts). What
  comes before and after it sounds as it did; inside, the regions play straight on as one clip. Merge works with the
  transport stopped; while it runs (usually a second or two; a long stretch, such as a whole song,
  can take longer) the screen says MERGING and every control waits. The Song menu ([Shift] + a jog
  click) holds Follow, Flatten Song..., which merges the whole song into one region, and Clear
  Song..., which removes every region; both ask first. A
  song holds up to 62 unique regions. SONG FULL says which limit was reached
  (NO MEMORY, 999 BARS, 128 REGIONS, TRACK HAS 64 REGIONS). Changing a track's type changes its
  copies in unique regions as it changes its clips, clips longer than 16 bars
  included. Launching a clip by hand takes only that
  track off the song; hold [Note/Session] and press [Play] to bring every track back. [Undo]
  takes back the last song edit, a deleted unique region with its notes, and [Shift] + [Undo]
  redoes it. A visit to a Slicer's slice editor stays one [Undo] when the song has unique
  regions: their copies' steps come back with it. The song saves with the project.
- **The song in the browser editor**: a Song view shows the song as a timeline. Drag clips and
  scenes from the session grid into it, drag regions to move, copy or resize them, set the song
  loop, and split, merge, color or delete a region from the panel beside it. Double-click a clip to
  edit its notes under the timeline while the region loops.
- **Right-click menus in the browser editor**: right-click a clip, scene, track, region, Mixer strip
  or effect, or press and hold it on a touch screen, for what can be done with it. In the Song view
  a region can be copied, pasted, duplicated, split where you clicked or made unique, and a clip in
  it edited or taken out.
- **Change instruments and effects from the browser editor**: the Sound view picks a track's
  instrument or type (Move, Schwung, MIDI, Conductor, Audio, Slicer), switches Keys and Drums, and
  adds, changes, moves and removes effects. It asks first wherever the Move does.
- **Bigger projects**: a project can now be about 4 MB (was 1 MB) and hold 640 automation lanes
  (was 160), making room for long songs.

### Changed
- **The browser editor's Settings page shows module settings only.** The Schwung settings it also
  listed (display, audio, screen reader, file browser) are changed on the Move, from the menu's Host
  Settings; changes made on the page could be undone seconds later or never take effect.
- **The screen reader speaks with Flite only.** eSpeak NG is no longer included, and the TTS Engine
  setting is gone. Its licence (GPL-3.0) covered the part of dAVEBOx that loads into the Move's own
  software and every module; without it, everything that loads there is MIT.
  Updating removes eSpeak NG's files from an earlier install.
- **During a session the Tools menu offers only dAVEBOx, to resume it.** Suspending dAVEBOx lands
  on that menu, and it used to list every other tool too; one with its own sound engine would have
  replaced dAVEBOx's and unloaded the session when you closed it.
- **The launch screen reads "Schwung base 1.10.0"**, the Schwung this build has been brought up to
  date with. It still said 1.7.3.
- **The INPUT bank is at the top of the IN column** on an Audio track's bank map, where a Slicer has
  PAD MODE. It was in SEQ, above SAMPLE.
- **Monitor On plays the input through an Audio track**, with its effects, level, pan and sends:
  the selected track when it is an Audio track, otherwise the Audio track you selected last. It
  follows that track's mute and solo. Only a project with no Audio track hears the input straight
  at the output, as every project did before.
- **[Back] cancels a Capture**: on the tempo or length choice, the clip, the tempo and the
  transport go back to how they were and nothing is kept; on the pick of an empty clip, nothing is
  kept. Either way the buffer is cleared. A jog click still keeps the take.
- **The browser editor's views are in a new order**: Sequencer, Sound, Mixer, Song. The HUD is no
  longer one of them: it is in the ribbon along the top, next to Mirror, and opens in its own tab.
- **A drum lane's note is set for the whole track, not per clip.** Every clip on the track, and
  the song, plays a lane on the same note, so retuning a lane in one clip no longer leaves the
  track's other clips and song regions on the old note. A clip copied from another drum track plays
  on this track's notes, and changing a melodic track to drum gives each pitch the same lane in
  every clip. Older projects take each lane's note from the clip that was active when they were
  saved.
- **A live print works past 16 bars.** Holding [Shift] on Bake's confirm prints a clip through its
  MIDI FX module by playing it; a clip longer than 16 bars, or a 2x or 4x print that would run past
  16 bars, was refused. Now the whole take is kept, up to 1,024 bars, and [Undo] takes it back in
  one step.
- **Menu rows say what a click does.** A row that asks first (a Yes or No, a name, a length, a
  pick) ends in ..., a row that opens another list or screen shows >, and a row with neither acts at
  once. So Quit... and Swap Module... now end in dots; Projects, Templates, Host
  Settings and Move Settings lose theirs and show >; Export to MIDI no longer shows ... although it
  never asked.
- **Deleting a preset from a module's My Presets page, and clearing an instrument list, now ask
  first.** Both used to act on a single click.
- A session uses about 250 MB less memory.
- **Saving no longer disturbs the audio**: a project is now prepared for saving in the background,
  so a big project no longer causes a late audio frame each time it saves.
- **Track solo is exclusive**: soloing a track un-solos the others. **Mixer solo adds**: solo as
  many mixer strips as you like.
- **Arp gate above 100 %** now lengthens each note, on SEQ ARP and LIVE ARP; a repeated pitch hands
  over cleanly instead of cutting the new note.
- **A scene launch switches each track exactly as launching its clip would**: same place in the
  clip, same quantize step, and the clip's program change sent.
- **Random steps play a different pattern each time you open dAVEBOx**, instead of the same
  "random" first pass every launch.
- **The browser editor follows the Move's rules**: changing Key/Scale asks "Transpose
  clips?" as the Move does, and a Move instrument another track already plays is not offered.

### Fixed
- A module that shows the Move's network address (`host_get_device_ip()`) now gets it, as on Schwung.
- A module that draws its own knob page now shows which of its parameters you automate in dAVEBOx, with the same filled or empty circle as dAVEBOx's own editor. A module that imports Schwung's automation mark now loads.
- A module that draws its own screen with Schwung's shared helpers now loads in dAVEBOx when it uses the newer ones (a scrollbar, a save-name preview, a footer given as a list of hints, a "Head: Tail" fit, a big value, an "is anything moving" check); before, the whole module UI failed to load. A footer given as a list of hints now prints them, rather than the list as raw text.
- A module's knob page in the sound editor now honours four things a module can say about a parameter, as on Schwung: `display: "big"` shows the value in big digits (a trig condition, a swing percentage) with no option panel over it; `peek: false` turns an option without the panel; `commit: "release"` tells the module only where you let go of the knob; and `turn: "absolute"` turns a two-option choice by direction. A module LFO picture synced to a note value now draws at the speed it plays.
- Modules that use Schwung's named colors get Schwung's whole palette, at Schwung's colors: a module importing a newer color name no longer fails to open, and eight names no longer paint a different color than on Schwung. dAVEBOx's own colors are unchanged.
- A module can read the session's key, scale, tempo and transport (`host_get_move_info`), as it reads Move's on Schwung.
- A module that declares its own settings (an API key, a mode) can be set up from the browser again: the Settings page lists each one below the host's settings, and a value set there is the one Schwung shows and the module uses (Schwung 1.10).
- In the browser's Sound view, a module's own editor is as tall as it is, instead of a fixed box that cut off a tall editor or left empty space under a short one. An effect on a Move track now shows its own editor and name there, and an editor now shows the values a knob moved for it (a macro) without reopening it. A module installed among utilities or other modules has its editor found too, and a Master FX editor opened in its own tab drives the Master FX instead of the first track (Schwung 1.10).
- **A module that draws its own editor screen now has My Presets and Module pages**, with the same
  rows as dAVEBOx's own editor: load, save, Save As, delete, help, swap. After a preset list, help or
  the swap list, Back returns to the module's screen on the page you left from.
- **A module's full-screen view now hears a USB MIDI keyboard and the jog touch**, as on Schwung.
  The notes you play still reach the track. It hears what reaches the track its module sits on:
  notes on a channel your MIDI In setting ignores, or played to another track, don't reach it, and
  a Master FX or Send module's view hears none.
- **A module that runs a background service keeps it looked after during a dAVEBOx session.** The
  service already kept running when you launched dAVEBOx, but nothing restarted it if it crashed.
  Now the session restarts it as Schwung does, and Schwung takes it back over when you leave, with
  no second copy. A service is still switched on and off in Schwung's own manager.
- **A chain LFO or modulation aimed at one pad, voice or part of a module now uses that parameter's
  range**: on a module that declares its pads once and names each pad's keys from a pattern (a
  `pad3_tune`), the chain knew nothing about those keys, so an LFO on one had no range and its value
  showed unformatted.
- **The LFO target list and macro picker offer all of a module's parameters**: a module that shows
  the same control on several of its pages offered only its few global settings, and an LFO on any
  page parameter had no range; one that declares its global settings apart from its pages left
  those out. Both now come through whole.
- **The browser connection can no longer load code onto the Move.** A request through it could
  tell the Move to load any file as an effect, and any website open in your browser could send one.
  It now refuses any request that loads a module or names a file, and refuses requests from other
  websites, and the Move loads instruments and effects only from its own module folders.
- **A website can no longer reach the browser editor by pretending to be the Move.** A page could
  give itself a name that points at the Move's address, and your browser then let it read, change
  and delete files through the editor. The editor now answers only the Move's own names (move.local
  and the like) and its address, and it takes changes only from its own pages, not from Move Manager
  or another page served by the Move. Signing in is still not needed.
- **A `]` or `}` in a preset or effect name no longer breaks the saved setup**: the file that keeps
  your Master FX and slots between launches was cut short at that character and could not be read
  back.
- **A USB MIDI controller can no longer hold [Shift] down**: its CC 49 was read as the Move's own
  [Shift], and some of its notes as the volume knob's touch and the pads.
- **Tempo-synced effects hold a steady tempo while dAVEBOx follows Move's clock**: delays and other
  synced effects bent in pitch every beat or two. A tempo change on Move is taken within a few beats,
  early in a session too.
- **Move tracks reach dAVEBOx's buses on a Move with any name.** On a Move renamed to, say, "Move3",
  they never went through the buses and the Move bus controls did nothing; with a second Move on the
  network, dAVEBOx could pick up that one instead.
- **A knob turn continues from the value the module is playing**: when a module or automation had
  moved a parameter, the next turn jumped back to where your hand left it. While you hold a step
  the knob still edits the step's lock.
- **The Preset row on My Presets shows `*` as soon as you turn a knob**, not only after you left
  the editor and came back.
- **My Presets opens on the preset that is loaded**, not on the first one.
- **A deleted preset is no longer named as the one a sound came from.** Deleting the loaded preset
  from the list left the Preset row naming it, its Delete could not clear it, and Save wrote the
  file back. Other tracks that had loaded the same preset forget its name too.
- **A knob a module leaves empty stays empty** in the editor: the knobs after it slid over and
  landed on the wrong parameters.
- **Turning a knob that shows or hides others no longer stutters**: the page was rebuilt on every
  step of the turn.
- **A module's live display in the editor (a meter or a playhead) moves smoothly**: it updated a
  few times a second.
- **The release includes every third-party licence notice it owes.**
- **A project opens with Session View at row 1.** It kept the last project's scroll, so a project
  with only its first rows filled looked empty until you scrolled back up.
- **Opening a project is up to 6 seconds faster**: about half of all opens held the loading screen
  that much longer than the project needed.
- **[Undo] on the Capture tempo or length choice cancels the capture**, as [Back] does. It used to
  take the take out but leave the choice up, so turning the jog put the take back with no Undo.
- **[Back] on a Capture while following Move's clock** stops the track at once and leaves nothing
  set to start again. If Move had not started yet, it no longer starts after the capture is
  cancelled. A Stop pressed while Move is still starting works the same way.
- **[Back] on a Capture after another edit says Kept**, and keeps the take's tempo with it. Before,
  it said Cancelled, kept the take, and put the old tempo back under it.
- **Monitor On remembers the Audio track you selected last** even when Monitor was Off or Rec at the
  time, and forgets it when you open another project.
- **The browser editor's Undo and Redo, pressed twice**, no longer bring back an older, unrelated
  clip edit after taking back a chord, pad mode, macro or sound change.
- **[Undo] after a Capture takes the capture back**: after capturing notes, it could say NOTHING
  TO UNDO, or take back an older chord, pad mode, macro or sound change instead.
- **Deleting notes in the browser's piano roll**: dragging with the Erase tool or the right button
  deletes every note it passes, and pressing and holding a note on a touch screen deletes it. Only
  the first note went, or none.
- **Editing a drum lane in the browser while another clip plays changes the clip you see**, not the
  one playing.
- **Undo in the browser editor takes back the Move's last change**: after a chord, pad mode, macro,
  sound or ARP IN change on the Move, it undid an older clip edit instead.
- **Redo of a LIVE ARP reset resets the arp again**: the screen showed the default values while the
  arp kept playing with the old ones.
- **Bake includes the automation of a clip's sequencer effects**: a clip with DELAY, NOTE FX, HARMONY,
  SEQ ARP or Dir automation was baked as if its knobs stood still, and the lanes then worked on the
  baked notes a second time. The automation is now in the notes and those lanes are removed; [Undo]
  brings both back. Bake scene, a bake through a MIDI FX module, Export to Live and Export to MIDI
  include it too.
- **A recording of the input keeps its last moment**: a take into an Audio clip was up to 3 ms short,
  a gap you could hear as a tick when the clip looped. Clips recorded before this keep theirs.
- **Session mixer moves record on every track**: with [Record] on, a volume, pan or send turned in
  Session View was kept only on the selected track. The others said ● LANE and recorded nothing.
- **Letting go of a knob always ends its recording**: changing page with a finger on a knob, or touching and
  clicking to its second parameter, could leave the first one recording itself again in every later
  take, until you relaunched.
- **Automation recorded after a switched-off lane was cleared plays**: [Mute] + touch, then [Delete] +
  touch, left the next recording of that knob switched off.
- **Sound snapshots hold the Sends' Return levels**: a snapshot saved in Session View left them out,
  so a recall brought back the Send effects but not how loud they are. Snapshots saved before this
  leave the Returns as they are.
- **Turning a SnapMorph no longer holds up the audio when a slow effect is in it**: some effects take
  a while to accept each new value, MVerb among them.
- **A SnapMorph on a Move track keeps its bus effects' values**: a project saved after the turn could
  reopen with them where they were before.
- **A knob with several targets follows a snapshot recall at once**: turned straight after one, it
  could throw its targets back to where the knob was before.
- **Macros and automation work with every effect on a Send or a Move track**: CloudSeed, Freeverb and Junologue
  Chorus could be chosen there, but turning the knob did nothing.
- **[Mute] + touch and [Delete] + touch work on MACROS and SOUND + CONFIG without entering the bank
  first**: they did nothing until you had clicked the jog. The knob rings also come back after them.
- **A macro with several targets**: clearing, switching off or recording its automation is one
  [Undo] (each target was its own), and a knob whose first target is a Level moves the others too.
- **Choosing (None) under + Add target** no longer removes every target the knob had, and pointing a
  target at another parameter keeps its Travel.
- **A module parameter that gives no value no longer freezes the MACROS page**: it held up the other
  knobs, and its turns piled up and landed at once.
- **[Undo] after clearing the macros** no longer throws away macros assigned since.
- **Moving a track to another Move instrument, or loading a chain preset that changes a module, asks
  first** when macros or automation would be left on the old sound. They stayed, and went on driving it.
- **A project the last release cannot read safely no longer opens in it**: a clip grown past 256
  steps (by Bake, Drum → Melodic, Print or a paste), a long automation lane, and a few other new
  kinds of content were saved in a form 2.0.1 still opened, where it cut them short and its next
  save kept the cut. Such a project is now saved so that 2.0.1 refuses it instead; ordinary
  projects still open there.
- **Undo of a scene bake no longer starts a clip**: clearing a playing clip and then baking its
  scene made [Undo] of the bake start that clip again, though the bake never stopped it.
- **LIVE ARP no longer leaves notes hanging** on a track playing a Schwung instrument: letting go
  of the pads just after the arp played a note could leave that note sounding (more often the
  faster the arp), and the same pitch then stayed silent until a panic.
- **LIVE ARP's notes all keep their Gate**: letting go of the pads cut the note the arp was
  playing short, and so did lifting one pad of a chord while the arp played that pad's note. Moving
  from one chord to the next no longer cuts the last note short.
- **Schwung->Link works, and is saved with each project**: it moved from Host Settings to
  Project Settings, is Off in new projects, and now sends the Schwung channels to Live in every
  set (it sent nothing when no track was routed to a Move instrument, and Live received the
  channels without audio). With Schwung->Link off it costs no audio processing.
- [Undo] after [Capture] + a side button puts back the whole row. It put back only the last
  track captured, and a second [Undo] had nothing to undo.
- Export to Ableton and Resample clip no longer cost the audio a late frame as
  each take starts: the project is copied for the take in the background.
- [Back] during a live print (Bake with [Shift]) says BAKE CANCELLED again. It said MAX LENGTH
  REACHED, and the screen stalled re-reading every clip, at a print's end as well.
- **A project past the size limit keeps its last good save**: quitting or suspending wrote it
  in full, past what a project can load back. They now keep to the limit too, so the notice reads
  PROJECT TOO BIG / NOT SAVED / REMOVE SOME CLIPS, and the project keeps its last save until it fits.
- **The browser editor shows the step settings of a clip longer than 16 bars**: its step strip
  showed trig conditions, ratchets and nudges only for the first 256 steps (16 bars), and none of
  a loop that starts past them. It now shows every step the clip plays, a drum lane's too.
- **A ratcheted step with several notes strikes them in the same order on every repeat**: the
  third repeat struck them in reverse, so the echoes after it took the other note's velocity, and
  a baked copy of the lane played its echoes louder or softer than you heard.
- **A drum hit through a Post MIDI FX module keeps the length it struck with**: turning a lane's
  Gate, or changing the tempo, while a hit sounded moved where it ended in the module. It now ends
  where its Gate put it when it struck, as a hit without the module does.
- **A clip longer than 16 bars, or with densely recorded automation, copies, cuts and clears whole**:
  a clip a Drum/Melodic conversion made longer than 16 bars (or a drum lane grown so), and a clip
  whose automation lane holds more than 512 points, copy, cut, paste and clear like any other,
  a clip or a row at a time, and a drum lane onto another; [Undo] and [Redo] put every part
  back. A held step writes automation on such a lane too. If the song's memory cannot hold the
  copy, the screen says CAN NOT COPY / NOT ENOUGH MEMORY and nothing changes.
- **[Undo] after a track becomes Audio or a Slicer, or leaves either, works with long clips**: a
  track holding a clip longer than 16 bars, a drum lane as long, or densely recorded automation
  keeps its one [Undo], which brings every clip back whole. If the song's memory cannot hold it,
  the screen says CAN NOT CONVERT / NOT ENOUGH MEMORY and the track stays as it was.
- **[Undo] and [Redo] put back every note as it was**: a chord whose notes had their own velocities
  and lengths came back with one of each, and a step holding more than 8 notes lost the rest.
- **Editing one step no longer levels the chords on other steps**: changing a step's note, velocity
  or length could give every chord elsewhere in the clip one velocity and one length.
- **[Undo] and [Redo] after a newer edit** no longer bring back a drum clip from an older one.
- **Bake follows SEQ ARP as it plays**: the bake always restarted the arp's pattern on a new note,
  even with Retrig off, and some notes landed or ended a little away from where you heard them.
- **Bake on a Slicer** no longer writes in echoes from delay settings the Slicer never plays.
- **Bake keeps a chord's notes in the order they play**: it listed them as they end, so a mono sound
  could play another note of the chord after a bake.
- **Bake works on a clip longer than 16 bars, and a 2× or 4× bake keeps every pass**: such a
  clip bakes whole (it can take a moment), a Slicer's REMIX included, and so do a drum lane that
  long and its whole drum clip. Baking 2× or 4× makes the clip as long as all its passes: a 16-bar
  clip baked 4× becomes 64 bars, where the bake used to stop at 16. [Undo] puts the clip back. If the song's memory cannot hold it, the screen says
  CAN NOT BAKE / NOT ENOUGH MEMORY and nothing changes.
- **Bake scene works on a row holding a clip longer than 16 bars**: such a clip used to be left
  out, and a 2× or 4× scene bake, or Apply Conductor under a longer Conductor clip, stopped at 16
  bars. Every track now bakes whole and keeps every pass (it can take a moment), and one [Undo]
  puts the row back. If the song's memory cannot hold it, the screen says CAN NOT BAKE / NOT
  ENOUGH MEMORY and nothing changes.
- **Bake through a MIDI FX module works on a clip longer than 16 bars**: a clip whose track has
  a Post MIDI FX module used to say BAKE FAILED when it was longer than 16 bars (or a drum lane
  was), and a 2× or 4× bake through the module stopped at 16 bars. It now bakes whole and keeps
  every pass, however many notes the module plays, and [Undo] puts the clip back. If the song's
  memory cannot hold it, the screen says CAN NOT BAKE / NOT ENOUGH MEMORY and nothing changes.
- **The MIDI browser previews into a clip longer than 16 bars**: the file plays in place of the
  clip (or its drum lanes), and the clip comes back whole when the preview ends. Nothing played
  before.
- **[Undo] of an edit to a clip with densely recorded automation** is no longer refused because
  another track's automation was written, or a lane elsewhere grew, since the edit. When the
  song's memory could not hold that clip's automation in the Undo step, [Undo] brings the notes
  back as long as that clip's own automation is unchanged.
- **Export a drum clip with a lane longer than 16 bars whole**: Export to Ableton and Export to
  MIDI used to drop that lane's hits past a point and put a ratchet or trig condition past 16
  bars on the wrong step. Every hit now exports on its own step. Exporting a long clip also no
  longer interrupts the audio while it is written; if a clip keeps changing while it exports, the
  export stops and the screen says CLIP CHANGING.
- **A clip waiting to launch when Launch is turned to Now** starts at the next step like any
  other launch: at the song position, cutting the old clip's notes and sending its program change.
- **Stuck notes with SEQ ARP**: a quantized or swung note still sounding when a clip with SEQ ARP
  took over (a clip switch, say) could lose its note-off and hang on the
  instrument until Stop; it now ends on time.
- Drums: two lanes playing the same note no longer leave one of them hanging. A hit on one used
  to end the other's note-off bookkeeping, so that note never got its note-off (a stuck note on
  a synth, and a stray note-off at the next play).
- Drums: a hit ringing on into the next clip keeps its own lane's Gate (it took the next
  clip's).
- **Changing a track's type**: a track with many notes changes a little at a time, silent until
  it is done, so the audio no longer stutters; pressing [Play] while a change waits to start
  stops it (CAN NOT CONVERT / STOP PLAYBACK) instead of converting while playing; memory set
  aside for a change that does not happen is given back; and [Undo] is no longer offered after a
  change to or from Audio that could not be undone (a clip longer than 16 bars, or unique song
  regions).
- **SEQ ARP keeps a pitch two notes share**: when two notes gave the arp the same pitch (a
  harmony landing on another note, say), the first to end took the pitch away from the other, live
  and baked. The pitch now stays until the last note holding it ends.
- **SEQ ARP holds 32 notes (was 16)**: a big chord with harmonies gave it more than 16 pitches, and
  the rest never played. With more than 16 held, it plays fewer octave copies.
- **Stop ends DELAY's echoes**: on a track routed to Move, every echo still to come played at once
  as a chord when you pressed Stop; on a drum track, echoes kept playing in time after Stop, Restart
  or Panic.
- **Every note ends, however many play at once**: with more than 32 notes sounding on one track, the
  extra ones never got a note-off and hung.
- **Quantize plays a note in the loop's last half step**: at Quantize 100 it belongs at the top of the
  next pass, and it never played at all.
- **Baked SEQ ARP keeps its steps**: a note ending exactly on an arp step lost that step in the bake,
  and a note held across the loop end (or echoes landing past it) lost the top of the loop.
- **Bake keeps one note where a harmony lands on a pitch already sounding**: with DELAY off it wrote
  two overlapping notes; playing, you hear one.
- **A baked drum hit is as long as it plays**: at Gate above 100 % a short hit baked shorter than it
  sounded, and at Gate below 100 % a short hit played longer after the bake. A baked drum lane now
  keeps its Gate.
- **SEQ ARP's Play Order keeps its order on long runs**: after a few hundred notes with the arp never
  empty (echoes feeding it), the newest notes started playing first.
- **SEQ ARP plays DELAY's echoes with Sync on**: most echoes fed into a synced arp went silent, and how
  many you heard changed with the tempo.
- **Many DELAY repeats no longer hang or drop notes**: a busy pattern with lots of echoes could fill
  a track's echo memory, and then a note could ring on forever or, with swing, never play. Now the
  latest echoes give way instead.
- **DELAY with Retrigger on no longer cuts notes**: a chord played only its last note, a held note
  ended when the next one started, and a dropped echo could cut a later note of its pitch. A chord
  now echoes as a chord, and baked clips match. A chord held to the loop's end under SEQ ARP also
  keeps playing into the next pass, and SEQ ARP under swing no longer keeps playing a note after
  it ended.
- **Short notes under swing no longer hang**: a short note late in a swung step could end before
  it started and ring on. It now plays its length from where swing puts it, up to the next note
  of the same pitch. Melodic and drum tracks.
- **No more stuck delay echoes**: echoes could hang on with swing (at some tempos), after a
  Conductor "Now" retrigger, or when a lot of echoes were in flight at once.
- **DELAY's Gate is honoured**: with a fixed Gate set, an echo is that long. Before, every echo
  rang until the note it echoed was released, so a short Gate on a held note did nothing.
- **Baked echoes sound as they play**: on a melodic track, a baked MIDI delay echo is now as long
  as the note it echoes (it was always short), and with Retrig on a new note cuts the echoes still
  ringing, as it does live. Echoes on the note's own pitch (pitch feedback 0, the default) now bake
  as one held note where they overlap, as they play, instead of a run of restrikes.
- **Baked SEQ ARP starts where it plays**: a baked arpeggio now starts on its first note with Sync
  off (and on the next beat of its rate with Sync on), and its Arp Steps pattern starts there too, as
  it does when it plays. It used to wait for a rate boundary and keep the clip's own step count.
- **An automation lane's own Loop reaches 256 steps at every resolution**: at the coarsest
  resolutions it stopped short (about 170 steps at 1/1).

#### Timing and playback
- **Every track follows the Conductor on the same step**, whatever its track number.
- **SEQ ARP with Sync off starts on the note**, as LIVE ARP does.
- **Restart from a page honours the clip's loop start.**
- **A recorded LIVE ARP follows the track's own Input Quantize.**
- **A tied note in step record lasts as long as the clip's resolution says**, at 1/8 and other
  resolutions.
- **Changing a playing clip's length keeps it in phase**, from the length knob too.

#### Mute, solo and stop
- **Solo leaves the Conductor's shift in place.**
- **Note Repeat respects a muted lane.**
- **Stop stops the looper.**
- **Aftertouch and pitch bend return to rest** on Stop and clip switch; an automated CC returns to
  its resting value like any other automated parameter.
- **The looper no longer stalls** when captured notes arrive out of order, and stores a live drum
  hit where you played it.

#### Editing
- **Shift, Stretch and Double move step conditions with their steps.**
- **Clip copy brings the clip's program and bank.**
- **Resetting a drum lane resets its effects**, and clearing a lane or clip clears its step
  conditions.
- **Reset gives the effects a new clip's values**, on the screen and in the saved clip alike.
- **Leaving the Conductor role clears its shift** on every track.
- **Undo leaves a playing clip's Iter count alone.**
- **Undoing a drum clip cut brings the cut clip back.** Undo used to restore only where it
  was pasted, leaving the original slot empty.
- **The drum DELAY knobs** Gate and Clock Feedback cover their full ranges.

#### Saving and export
- **Mute, solo, Stretch, a step tap, the LIVE ARP latch and the end of a recording** all mark the
  project for saving.
- **The LIVE ARP latch is saved.**
- **Templates keep the groove**, per-track groove amounts and input quantize.
- **Every step condition of a drum lane is saved**, past the lane's current length too.
- **Export to Ableton writes the project's real key and scale.**

#### Manual
- Corrected where the manual and the Move disagreed: the LIVE ARP latch gesture, Live merge,
  clip blink rates and the Shift+Back confirm.

## [2.0.1] — 2026-11-20
2.0.0 was a test release; this section lists everything new since 1.1.3.

### Added

#### Audio tracks
Choose **Audio** in a track's Instmt/Dest picker.
- **Record straight from the Move's microphone or line input** into a clip — press Rec on an
  Audio track. Record a new take or layer over what the clip already plays, and monitor the
  input through the track as you go, with input gain, stereo or mono, and a level meter on the
  new **INPUT** bank.
- **Play a sample in every clip**, in time with the project — WAV or AIFF, auditioned as you
  browse.
- **Warp to the project's tempo** keeping the pitch, retune with it, or chop it like an old
  sampler (Vintage).
- **Loop points as fine as a single sample**, with the loop's length set in bars.
- **Loop or one-shot clips**, played forwards, backwards or ping-pong.
- **Free timing**: let a sample run at its own speed, off the grid.
- **Pitch, detune, gain and offset** per clip, and **trim and normalize** samples on the Move.
- **Samples up to 30 minutes long.**
- **Automate** a sample's gain, pitch, detune, tempo and direction.
- **Turn any track into an Audio track**, its clips resampled as they sound.

#### Slicer tracks
Choose **Slicer** in a track's Instmt/Dest picker.
- **Chop one sample across the pads** — evenly, at its transients, tapped in as it plays, or by
  hand — into up to 128 slices, and play and sequence them like a drum track.
- **Shape every slice**: pitch, detune, gain, reverse, attack, decay, and how it plays.
- **Give each step its own sound**: pitch, length, start and direction.
- **Warp the sample to the project's tempo** at its own pitch, with the slices still hitting
  instantly.
- **Convert to kit**: turn the slices into a native Move drum rack.
- **LIVE ARP** plays slices, and templates keep a Slicer whole.

#### Audio and Slicer tracks, both
- **Copy and paste clips** between Audio and Slicer tracks.
- **Follow the Conductor**, which repitches them.
- **Undo** every sample change except an overwrite.
- **Purge samples** (Project Settings) clears out the ones nothing uses.

#### REMIX
A loop remixer for Audio and Slicer tracks, on the FX column of the bank map.
- **Rearrange a loop live**, from gentle to wild: cut the bar up and reorder it, then add
  shuffle, reverse, stutter, gaps and pitch.
- **80 ready-made remixes** to start from.
- **Each clip keeps its own**, and changes land on the next bar.
- **Bake** a remix into the clip.

#### Resample and Flatten
From the **Sample** menu and TRACK CONFIG.
- **Resample a scene** into a sample that loops exactly, with optional warm-up and tail bars. It
  lands in your sample library, where Move's sampler can use it too.
- **Resample a clip**, as you hear it or dry, or in place on an Audio track.
- **Flatten a track** into an Audio track, recording before or after its effects, on Schwung
  and Move instruments alike. Undo brings the original back.
- **Faster than real time** wherever the sound allows.

#### Live merge
- **Audio tracks join a Live merge**, each recording what it plays into its own sample.

#### Export to Ableton
- **Audio and Slicer tracks export as Live audio tracks**, every clip recorded as it sounds,
  REMIX and the Conductor included.
- **Faster**, with each take's progress shown.

#### Mixing
- **A channel strip on every track**: a one-knob compressor and a 3-band EQ with a sweepable
  mid. On MIX's second page, and in Session View on the map's **EQ** and **COMPRESS** columns.
  It is automatable, in snapshots and SnapMorph, editable in the browser, and exports to Live.
- **Mute Mode**, in each track's settings: mute the notes (as before), or mute the sound and
  keep the notes playing, so tails and delays are there the moment you unmute.

#### Macros
- **Ranged macros step across their own range** on a dAVEBOx bank knob or a sample setting,
  with Lo and Hi shown in the setting's units (BPM, dB…).

#### The HUD
A full-color companion to the Move's screen in the browser, opened from the web manager or a
tablet's home screen.
- **Follows what you do on the Move**, and shows more than the OLED has room for: every knob
  with its value, waveforms with a playhead, every automation lane with its curve, and which
  page of a bank you're on.
- **Work from it**: turn knobs, switch tracks and press the bank map's pads.
- **Shows Move's own screen** while you edit a Move instrument, and a module's own drawn pages.

![The HUD on the NOTE FX bank: the clip's notes above the bank's knobs](https://raw.githubusercontent.com/legsmechanical/dbxhost/main/docs/readme/web-screen-notefx.png)

![The HUD in an instrument's editor: Tenebrae's Filter page, its filter curve and envelope drawn over the knobs](https://raw.githubusercontent.com/legsmechanical/dbxhost/main/docs/readme/web-screen-instrument.png)

#### The browser editor
- **Works on a tablet or a phone held sideways**, and can run full screen from the home
  screen.
- **Knows Audio and Slicer tracks**: a Slicer's roll shows its slices.
- **Editors stay loaded**: coming back to a track shows its instrument and effect editors as
  you left them, instantly.
- **Effects' own editors** open as an instrument's do (Tape Echo 2, 4K EQ).

#### On the Move
- **Dictation**: hold Rec on any on-screen keyboard and say the name. It runs entirely on the
  Move, in English, from the mic or line input. An optional download (about 113 MB) from
  Project Settings.
- **Battery level** in Project Settings, and a warning card when the battery runs low.
- **The bank map follows you** between Track and Session View.
- **A comma** on the on-screen keyboard.

### Changed

#### Banks and menus
- **Arp Steps and RPT GROOVE's Nudge are jog pages.** Turn the jog on SEQ ARP or LIVE ARP for
  each step's pitch and velocity, and on RPT GROOVE for Nudge. The header shows the page.
- **The Sample button opens a menu** of what it can do in each view (Bake, Resample, Live
  merge). Shift + Sample no longer starts a Live merge.
- **DRUM LANE and ALL LANES are one box** on a drum track's bank map.
- **Modules are named in full** (NuSaw, Freeverb) instead of by a two-letter mark.

#### Playback
- **Launch Now picks up at the song position** when the clips differ in length, as a quantized
  launch does.

#### Projects and versions
- **A new project format.** 1.1.3 and earlier can't open projects this version saves (answer
  **No** when one asks to erase); this version opens everything 1.1.3 saved. A project from a
  newer dAVEBOx is never erased.
- **The version is easy to find**: on the loading screen and the web manager's System page.

#### Manual
- **Rewritten and reorganised** into seven parts in plain, step-by-step language, with new
  chapters, pad maps and diagrams, and a new HTML layout. Links to the old manual's numbered
  sections no longer land in the same place.

### Fixed

#### Timing and playback
- **Move's own instruments play in time with everything else.** They trailed the other tracks
  by about 9 ms.
- **A fast spin of the volume knob** no longer stutters Move instruments.
- **A knob turned while playing** sets where its automation rests when you stop.
- **Step conditions** (Iter, Random, Ratchet) survive a save on a clip whose loop doesn't start
  at step 1.
- **Undoing a scene bake with Apply Conductor** shows the responders as on again.

#### Modules
- **Aftertouch reaches a track's MIDI effect**, Pre and Post.
- **Locks on DR32's synth-engine pads** take the value you set.
- **Delete + knob clears automation** on a drum module's pad pages (DR32).
- **A module with several drawn pages** shows each one, not the first one everywhere.
- **Touch + click on a module's text parameter** opens the keyboard.

#### Screens and hints
- **Footer hints say what a gesture does** — the Shift + click on each screen and row — and no
  longer name gestures that do nothing there.
- **No "Move crashed" flash** when you open dAVEBOx SA from the Tools menu.

#### The browser editor
- **Module editors open in a fraction of a second** (a large instrument took 10–27 s).
- **No slowdown with several module editors open.**
- **Keeps up with the transport**: Play / Stop and the session grid follow the Move.
- A clip's ≡ menu no longer closes by itself while playing, a click on the session grid is no
  longer lost, and Fit and Snap no longer cover the step band on a narrow window.

## [1.1.3] — 2026-10-28

### Fixed
- **The power button asks POWER OFF? again — and only when you press it.**
  1.1.0 sometimes asked by itself every few minutes (the Move's battery
  updates were taken for presses), and only the first press of a session
  worked: the Move kept the rest waiting and showed its own shut-down screen
  as soon as you left dAVEBOx. The Move now decides what is a press, and
  dAVEBOx answers it every time. Battery and charger updates reach the Move
  again too. (1.1.1 had switched the power button off while this was fixed.)
- **The web page stays connected on iPhone and iPad.** It dropped and
  reconnected every few seconds there; Mac and PC were fine.

### Changed
- Power-button messages and web-page connections are written to the log, so
  a bug report shows what happened.

## [1.1.2] — 2026-10-27 (test build, not in the Schwung catalog)

### Changed
- **The power button asks POWER OFF? again**, as in 1.1.0, but only for a real
  tap or hold. Every power message the Move sends is now written to the log
  with its contents, and so is each time the question comes up — a bug report
  sent after it pops up by itself shows what arrived.
- **The web manager logs why each connection closed**, so a bug report can
  show why the page keeps reconnecting.

## [1.1.1] — 2026-10-27

### Fixed
- **The POWER OFF? question no longer pops up by itself.** On some Moves it
  appeared every few minutes without the power button being touched. dAVEBOx
  no longer answers the power button while that is investigated: to turn the
  Move off, leave dAVEBOx with **Shift + Back** (it saves), then use the power
  button as usual.

## [1.1.0] — 2026-10-25
The Pad Mode bank, one-envelope automation, project templates, and backup of
projects from the web manager. A [video tour of what's new](https://youtu.be/69dkHiiK3-0) walks through
it on a real Move.

> ⚠ **Projects saved in 1.1 lose their automation if opened in 1.0.0.** Projects
> from earlier versions are converted when 1.1 opens them; once saved, they can't
> go back. Keep a backup (Projects page in the web manager) if you may downgrade.

### Changed
- **LED animations run in the hardware, at dAVEBOx's tempo.** Move's LED
  controller can fade, pulse and blink on its own, and dAVEBOx can now ask it
  to: while the sequencer plays, dAVEBOx sends the LED controller the MIDI
  clock Move would, so those animations follow the song (when dAVEBOx follows
  Move's clock, Move's own clock is used). In Session View a **playing clip
  now pulses and a queued clip blinks exactly as they do on Move**, smoothly
  and on the beat, instead of the stepped software blink. The same smooth
  pulse now marks the **selected project in the project picker** (the loaded
  one stays solid white) and **every function button that blinks**: Loop when
  a view is latched, Capture when armed, Mute when a track is soloed, the exit
  hint with Tap Tempo open, and the Shift shortcut hints. Rec's "stopping at
  the end of the page" and merge-notice flashes stay a faster hard blink, so
  they still read as urgent. Pads still change color at once on note on and
  note off.
- **The CHORD bank is now the Pad Mode bank, on every melodic track.** Its
  first knob, **Mode**, picks the pad layout (Scale, Chrom, Piano, Chord,
  Custom) and the other knobs are that layout's settings; each layout keeps its
  settings when you switch away and back. The TRACK CONFIG **Layout** row is
  gone (Shift + Step 8 still steps through the layouts), and so is the Chord
  layout's explainer card. **Delete + jog click** on the bank resets the
  current layout's settings (Mode, Instr and Custom chords stay).
- **Split the pads in Scale and Chrom** into zone A (left / bottom) and zone B
  (right / top), each with its own **Oct** and **Trans**; zone B shows its colors
  swapped (root dim white, other notes in the track color) so the zones read apart.
- **Shift + Octave moves zone B only** — the B split, Piano's top octave, or the
  pads above the chords in Chord and Custom. Octave alone moves the whole
  surface, in Custom too (it used to move the part you touched last).
- **Piano: zone A / B octave and Transpose**, and a **Bass** instrument (four
  strings, E A D G, seven frets across).
- **Chord:** **Map** (Diatonic, or Function: I vi iii, IV ii, V vii°, I up);
  **Bass** and **Bass Octave** are one knob (Off, −1, −2); **Strum** is now
  **Pad Oct**.
- **Custom on the Pad Mode bank:** **Hold** *Play* (a held chord pad just plays,
  so the pads above play with it), **Chd Oct**, **Pad Oct**, **Trans**, and a
  **chord card** with the Chord card's knobs (Root, Stack, Inv, Sprd, Bass, Oct,
  Reset): hold a chord pad on the bank and build it by name. One Undo per hold.
- **Instrument: None is now a Schwung track with nothing loaded** — the state a
  new project's tracks 5–8 start in. The track keeps its MIDI effect, effects,
  levels and Presets, so a chain preset can be loaded without first choosing a
  stand-in instrument. Choosing None on a Schwung track removes its instrument.
  Projects with a track set to None open this way (still silent; anything left
  loaded in that track's slot is cleared).
- **Picking a module from TRACK CONFIG leaves you on the menu** (on the row you
  filled) instead of opening its editor; click the row to edit it. Picking from
  the bank map's module pads still opens the editor.
- **Automation is one envelope per lane.** Points glide into each other — there
  is no Smooth setting and no Curve / Punch mode any more, and every lane has
  Wrap. Holding a step and turning a knob writes a **punch**: the value held flat
  across that step, jumping in from and back out to what the lane was doing
  around it; press a later step to stretch it across several. Choice and on/off
  parameters still step from value to value.
- **Every lane starts where its parameter rests.** A lane's first point brings a
  point on its first step carrying the parameter's resting value, so a lane that
  starts later in the loop no longer depends on what the knob happens to be.
- **One resting value per parameter, per track.** Turning a knob sets it while
  nothing automates that parameter — when stopped, or in a clip without
  automation for it. It is what you hear on Stop and in clips without automation.
  While the playing clip automates the parameter, a turn only overrides it.
- **Delete + step removes just that step's points** — deleting a punch gives the
  lane back as it was before it. A step after a punch lights up: it holds the
  point the punch jumps back to.
- **Projects from earlier versions are converted when opened** and play the same.
  Once saved, dAVEBOx 1.0.0 opens them without their automation.
- **AUTOMATION lane list footer:** shows **SHFT JUMP** on a lane you can jump to,
  and **CLK CLEAR** on the Clear all row; the self-explanatory JOG ROW and BACK
  CARD are gone.
- **New automation lanes start on Wrap: Reset:** the last value holds to the end
  of the loop, then the lane jumps back to its start, instead of gliding round.
  Lanes in existing projects keep the Wrap they were saved with.
- **Delete + click on the AUTOMATION screen clears just the lane under the
  cursor** — it used to clear all of the clip's automation from anywhere on the
  screen. The **Clear all** row still clears everything.

### Fixed
- **A track emptied in TRACK CONFIG stays empty.** Setting a Schwung track's
  instrument to None, or removing its last module, was undone at the next
  launch: the old instrument came back, sometimes as a preset the track had
  been named after long before.
- **Automating a choice that has names lands on the right one.** Holding a step
  and choosing an option by name could store a different one (and the value it
  rests on was off by one too), so playback played the wrong option and the
  readout disagreed with the knob.
- **Removing a middle insert effect no longer moves the ones after it** when the
  project reopens. They stay in their slots, and their automation and macros
  still reach them.
- **A chain preset with a MIDI effect is silent no more** when loaded onto a
  track that had no MIDI effect: the track now plays what the effect makes.
- **Loop double (Shift + Step 15) with automation:** the step buttons now show
  the copied automation on the new half straight away (they kept showing the old
  lane until something else refreshed it — the same after crop, resolution,
  stretch, nudge and clock shift), and a Wrap: Reset lane's copy starts at rest
  again, as each pass of the old loop did, instead of holding what the first
  half ended on.
- **Stretching an automation value:** turning the knob after a stretch now
  changes the whole stretched range, not just the held step; a stretch that
  wraps round the loop on a Reset lane gives the resting value back after it;
  a refused press no longer undoes the stretch.
- **Live export** ignores automation points left outside a narrowed loop
  (they never play), instead of building the loop-end jump and the steps from
  them.
- **AUTOMATION screen:** Delete + click on the aftertouch row no longer leaves
  the cursor on Clear all.
- **Pad map:** after a Shift + click jump to a bank (a sequencer knob, a level,
  a macro) the map marks AUTOMATION, as it already did for an editor; an
  instrument or FX pick from the map closes only the AUTOMATION screen, not
  another bank you opened from the map.
- **Holding a step** no longer shows values from an earlier visit to the
  AUTOMATION screen, and on MACROS shows held values only for the track you
  are on.
- **Live export: a Wrap: Reset lane now jumps where it should.** It used to slide
  down from its last value to the resting value across the loop end. The Live
  set now holds the last value to the loop end and jumps back, as dAVEBOx plays
  it.
- **Live export: choice and on/off lanes now step.** dAVEBOx holds each value
  until the next one; the Live set drew a slide between them. It now holds and
  jumps the same way.
- Opening an editor over the AUTOMATION screen — the pad map's INSTRUMENT,
  MIDI FX or FX pads, after a Shift + click jump or straight from the lane
  list — left the step buttons showing the lane. They return to notes now, and
  show the lane again when Back brings you back to the list.
- With an editor open from the pad map, the map now marks that editor (INST and
  the INSTRUMENT pad, or that FX / MIDI FX pad) instead of the bank under it.
  After a Shift + click jump it marks AUTOMATION, since you are still in the
  automation context, and picking AUTOMATION there takes you back to the lane
  list (it used to do nothing).
- Opening an editor from the pad map while on the AUTOMATION screen now leaves
  AUTOMATION: Back from the editor returns to the bank you were on before, not
  to the lane list.

### Added
- **The sequencer's page in a module editor.** While the transport runs, the
  bottom row of a module's pages shows the track's page bar (as on the track
  overview) in place of the hints, which come back when it stops. With the
  transport stopped, or on the TRACK CONFIG menu, **Left / Right** show
  **SEQUENCER PAGE** with the page number (e.g. 2/4).
- **Back up and restore projects** from the web manager's new **Projects** page
  (`move.local:7700`): download one project or all of them (with your templates)
  as a single file, and upload one to bring its projects back as new projects —
  on this Move or another.
- **Power off from inside dAVEBOx.** The power button now asks **POWER OFF?**;
  Yes saves the project and the Move set and turns the Move off. It used to show
  Move's own prompt, and the Move stayed on.
- **See an automation lane.** A lane's operations on the AUTOMATION screen now open
  as a short menu at the top, with the whole lane drawn as a graph below it — the
  page bar along its bottom and the playhead running through both. Holding a step
  (or Shift + click) to reach the parameter's bank, MIX or MACROS shows the lane's
  current page over the other half of the screen, with the held step marked — on
  a module's own editor too. A punch draws flat with hard edges, a point as a glide.
  With Seq Follow on, a lane's page follows its playhead, as the note steps do.
  The page graph's bottom edge shows which page of the lane you're on. While a step
  is held in a module's editor, or after Shift + click took you there, only that
  lane's knob turns and the editor stays on its page; the footer shows what a Shift tap does (POINT / PUNCH) there and on MIX
  and MACROS.
- **Custom chords from a USB keyboard** — hold a chord pad and play keys to add
  or remove notes, or hold keys and tap an empty chord pad. Keys work just like
  the pads: six notes at most, and edits are not recorded or captured.
- **Modules with their own editor screen now show it** — a module that draws its own editor in Schwung (instead of the standard pages) opens that same screen in dAVEBOx, with its own knob, jog and pad behaviour. A drum module whose pads jump to the drum you hit now does so here too; pads still play and record on the track. Its knobs are automation like any editor knob: hold a step and turn for a lock, or turn while recording.
- **Several project templates, and a Templates screen.** **Save as Template...**
  in Project Settings asks for a name and adds a template; **Templates...** lists
  them, each with Rename, Replace with Current and Delete. Creating a project
  still asks Empty or Template; Template now opens the list to pick from. A
  template you already had is kept, named "Template".
- **+ Add lane on the AUTOMATION screen:** add an empty lane for any parameter —
  chosen as you would choose a macro's — and set its Wrap, Loop, Rate and Scale
  before writing anything into it.
- **Stretch an automation value across steps.** On the AUTOMATION screen, hold a
  step of a lane and press a later step: the held step's value now carries up to
  and including that step, like stretching a note. It reaches into later bars
  (page with Left / Right while holding) and wraps round the end of the cycle.
  It works on the clip's step grid too: hold a step, turn a knob to set a lock,
  then press a later step to stretch that lock. Press the end step again to
  shorten it, as with a note; the range lights up while you hold.
- **Hold a step to see its automated values.** While a step is held, every
  automated parameter on screen — bank cards, the editors, levels, MIDI mix and
  macros — shows the value it plays at that step, then returns to its own value
  when you let go.

## [1.0.0] — 2026-10-20
The first full release. dAVEBOx SA is the successor to dAVEBOx, and replaces
it in the Schwung module catalog. It needs Schwung 1.7.3 or newer.

### Added
- **Video tutorials, linked from the manual.** Seven short videos walk through
  dAVEBOx on a real Move ([playlist](https://www.youtube.com/playlist?list=PLYG911Ay8pgk)).
  Each section of the manual that a video covers links to the moment it starts.

### Changed
- **dAVEBOx SA's folder on the Move is now `daveboxSA`** (it was `dbx-host`).
  It is moved automatically the first time you launch dAVEBOx — your projects,
  exports and settings come with it.
- **MIDI exports go to `daveboxSA/MIDI`.** An existing "dAVEBOx MIDI" folder is
  moved there on that same first launch. The MIDI browser lists the `daveboxSA`
  folder with just its MIDI folder inside, and the Files page of the Schwung web
  manager has a **dAVEBOx MIDI** link to it.

## [0.0.21] — 2026-10-18 (test build, not in the Schwung catalog)
### Added
- **Module shortcuts on the bank map.** While you hold the jog, the right-hand
  pads open the track's MIDI FX, instrument and FX 1–4 editors. The screen
  briefly names the slot and what is loaded there; the editor opens when you
  let go.
- **Modules follow dAVEBOx's key and scale.** An instrument or MIDI effect
  that follows "the host's key" (set to Host) now gets dAVEBOx's key, scale
  and tempo, and follows them as you change them.
- **MIDI FX on Move tracks and MIDI tracks.** The **MIDI FX** row in the Sound
  menu is now on Move tracks and MIDI tracks as well as Schwung ones: load an
  arpeggiator, a chord or any other MIDI effect, and the track's notes go
  through it on their way to Move's instrument or out of the MIDI port. It
  stays with the track when you change what it plays.
- **MIDI effects can sit Pre or Post.** A MIDI effect module's Module page has a
  **Position** row. **Post** is what you had: the effect plays on top of the
  clip. **Pre** puts it in front of the sequencer: what you play goes through
  it, and its output is what you hear, record and capture — so a chord effect
  records chords and an arpeggiator records its arpeggio — and the clip plays
  back without it. Every MIDI effect offers it, on Schwung, Move and MIDI
  tracks. It replaces **Notes to Seq**; a project that used it opens at Pre.
- **Bake includes MIDI effects.** Baking a clip whose track has a MIDI effect
  module in play (Post) now plays the clip and records what you hear — the
  module included — for the loops you picked, then bypasses the module. Back
  cancels. Scene bakes and Export to Live still leave the module out, and now
  say which tracks.
- **Narrate a mirror recording.** The web mirror can now record your voice
  into the video, beside the screen and the device's sound. On the mirror
  page, open the **Mic** list and pick **This computer's mic**: the first time,
  the page moves to its secure address (`https://move.local:7701/mirror`) and
  your browser warns about the certificate — accept it once — then asks to use
  the microphone. After that the list names every microphone the computer
  has; pick one, set the level with the slider beside it, and record. The
  voice is only recorded, never played back on the page.
- **Card Hold.** A new row in the global menu sets how long a knob's page
  stays on screen after you let go of the knob: **Off** (it goes with your
  finger, as before), **0.5 s**, **1 s** or **2 s**. It applies to the bank
  page in Track View and the mixer page in Session View, and is remembered
  across projects.
- **Groove.** Swing has grown into a groove. In Project Settings, **Groove**
  picks the project's timing feel — Off, Swing 1/16, Swing 1/8, or a groove
  loaded from a file — and **Groove Amt** sets how much of it you hear. A
  loaded groove can move notes early as well as late and shape their
  velocities; **Grv Timing**, **Grv Velocity** and **Grv Random** appear for
  it, to set how much of each you want.
- **Load a groove from a MIDI file or an Ableton groove.** **Browse...** in
  the Groove list opens your files; click a MIDI file or an Ableton `.agr` and
  you hear it as soon as the jog rests on it; click to keep it and return to Project Settings, or
  Back to return to the groove you had. The list opens on the file the
  project's groove came from. The groove is saved with the project. A MIDI file is
  read on the grid its notes were played on — 1/8s, triplets, 1/16s or 1/32s.
- **Groove per track.** Each track follows the project's groove amounts until
  you give it its own. **Grv Amt** at the foot of a track's sound menu reads
  Global; turn it and that track takes more of the groove than the rest, less,
  or none (0 % plays straight). With a loaded groove, **Grv Timing**,
  **Grv Velocity** and **Grv Random** can be set per track the same way.

### Changed
- **A MIDI effect at Post runs first.** The clip's notes now go into the
  module, and the track's own clip effects — NOTE FX, Harmonize, MIDI Delay,
  SEQ ARP — work on what the module plays. A MIDI Delay echoes an
  arpeggiator's notes; Harmonize stacks on a chord module's chords. On a drum
  track the module's notes play on the lane whose note they are.
- **Bake runs a Post MIDI effect at once.** Baking a clip whose track has a
  Post MIDI effect no longer plays the clip: a copy of the effect works through
  it in a moment, playing or stopped, and the clip holds what you would hear.
  Drum clips too. Hold **Shift** on the confirm to print it live as before.
- **Live Merge on a track with a Post MIDI effect** records what you hear —
  the effect included — and then bypasses the effect, as Bake does, so the
  merged clip doesn't play through it twice.
- **Session map: the FX pads moved one column right**, so they no longer sit
  directly beside the mixer pads.
- **MIDI FX sits above the instrument** in a track's sound menu, so the rows
  follow the signal. The menu still opens on the instrument row.
- **The bank map's track switches moved to Steps 1–8.** While you hold the jog,
  Steps 1–8 pick the track, each lit in its track color with the current track
  blinking color / white. The right-hand pads are dark on the map now.
- **The bank map is hold-only.** Hold the jog and the map is up; let go and it
  is gone. A click no longer leaves the map on screen, so there is nothing to
  close afterwards. Tap as many pads as you like under one hold. The footer
  reads **HLD BANKS** where it said CLK BANKS.
- **Touching the jog always shows the current bank's page.** The **Jog Touch
  Card** switch is gone from the global menu.
- **New projects get a name of their own.** A project made on an empty pad is
  named with two plain words — *Quiet Harbor*, *Amber Finch* — instead of
  Project 7. Rename works as before.
- **Swing Amt and Swing Res are now Groove and Groove Amt.** Existing projects
  open with the same swing. Shift + Step 7 jumps to Groove Amt.
- **Recording under a groove plays back what you played.** With Input Quantize
  off, a note you record is now stored so that the groove plays it back at the
  moment you played it. Before, swing moved it a second time, so a part played
  with a swung feel came back swung twice. With Input Quantize on nothing
  changes: the note snaps to the grid and the groove moves it from there.
- **A light touch on a knob or the jog wheel no longer flickers.** Resting a
  finger lightly could make the touch drop out and come back, and the knob's
  page or the bank card blinked with it. A touch now has to be gone for a tenth
  of a second before it counts as let go.

### Fixed
- **Latching a drum repeat with Loop + a rate pad plays it.** Holding Loop and
  then tapping a rate pad (Repeat Play) or a lane pad (Repeat Set) marked the
  latch and lit the pad cyan but played nothing; a quick press also undid its own
  latch. Both now latch a repeat that keeps playing.
- **Session pan moves off centre one detent at a time.** A slow turn of a pan
  knob kept snapping back to C; centre is now sticky only on the way in.
- **The header names the instrument straight away**, on the first screen and
  right after a project loads.
- **A send bus's title names the bus** (SEND A > …), not "T0".
- **SEQ ARP no longer leaves a note hanging.** Turning the arp on while a note
  was sounding kept that note playing until the effects were reset or the
  transport stopped.
- **ALL LANES resolution turns from where the lanes are.** The first turn of
  ALL LANES' resolution knob, either way, used to jump every lane to 1/32;
  it now moves one step from the selected lane's resolution.
- **Move Settings: the Wi-Fi menu no longer throws you out.** Entering Wi-Fi
  from Project Settings → Move Settings... used to drop you back on Project
  Settings.
- **Letting go of the bank map with a finger still on the jog shows the bank.**
  It sometimes did not — after picking from the map over a menu or editor, or
  when the touch began on a screen that takes the jog.
- **Chain presets past the 32nd load.** With more than 32 chain presets, some
  never loaded and others loaded the wrong preset. Every preset in the library
  now loads, including ones added while dAVEBOx is running.
- **Notes to Seq under a groove: overlapping notes keep their own lengths.**
  With a groove on, a note a MIDI effect generated could be recorded up to a
  position too long or too short when another generated note was still
  sounding.

## [0.0.20] — 2026-10-12 (test build, not in the Schwung catalog)
### Added
- **Record what a MIDI effect generates (Notes to Seq).** MIDI effects that make
  their own notes — Beat Bank, Euclidrum and other pattern generators — now have
  a **Notes to Seq** switch on their Module page. With it on, the notes they play
  count as playing on that track: Record writes them into the clip and Capture
  keeps them. A repeating pattern is recorded once. When the pattern is in the
  clip, bypass or remove the effect so it isn't played twice.

### Fixed
- **Clock-driven MIDI effects start every time.** Beat Bank (and other
  sequencing MIDI effects) started on the first Play of a session and then only
  now and then. They now start on every Play.
- **Knobs on a module's own screen respond as they do in Schwung.** On screens
  a module draws itself (Beat Bank's pattern screen, for example), a knob that
  is geared down — Beat Bank's knob 8, which switches genre — barely moved or
  did nothing, and the others were slow and uneven. Each detent now counts.

### Changed
- **A module's preset list no longer wraps.** In the module editor's preset
  page, turning the jog past the last preset jumped to the first, and back from
  the first to the last. It now stops at both ends, like every other list.
- **Two-value knobs have a direction.** An Off/On or two-choice knob (Mix /
  Reverb) used to flip whichever way you turned it. Now right is On (or the
  second choice) and left is Off (or the first), and it does not wrap. It takes
  the same short turn as any other choice knob.

## [0.0.19] — 2026-10-10 (test build, not in the Schwung catalog)
### Added
- **Custom chords layout.** A fifth pad layout for melodic tracks (Shift +
  Step 8, or the Layout row in TRACK CONFIG): the bottom row is eight chords
  you build yourself, the other three rows are the Scale layout. Hold a chord
  pad and tap notes to add or remove them, up to six per chord. The chord row
  and the upper rows each have their own octave — **+ / −** move whichever you
  touched last — and holding a chord while pressing **+** or **−** moves just
  that chord. Delete + a chord pad clears it. You can also hold the notes
  first and tap an empty chord pad to store them, and Copy + chord pad, then
  another, copies a chord (Shift + Copy moves it). Chord pads are cyan.

### Fixed
- **Clock-driven MIDI effects now run with dAVEBOx's transport.** Sequencing
  MIDI effects in a track's instrument (Beat Bank, Euclidrum and the like)
  never started, because dAVEBOx sent its Start, clock and Stop only to
  external gear. Pressing Play now starts them, and Stop stops them. Tempo-
  synced LFOs on an instrument follow dAVEBOx's transport the same way.
- **Instruments and effects sync to dAVEBOx's tempo.** Tempo-synced arps,
  delays and LFOs inside an instrument (TinyK's arp, Vesper) used the Move
  Set's tempo instead of dAVEBOx's BPM. They now get dAVEBOx's tempo exactly,
  whether it is playing or stopped. In Clock Follow they follow Move, as before.

## [0.0.18] — 2026-10-09 (test build, not in the Schwung catalog)
### Changed
- **The launch question looks like dAVEBOx.** Choosing dAVEBOx in Schwung's
  Tools menu asked "Move will restart" in Schwung's plain overlay. It now uses
  dAVEBOx's own dialog: a header, the message, and No / Yes buttons. Yes is
  already highlighted, so one click still launches; turn the jog to No, or
  press Back, to cancel.

### Fixed
- **Capture keeps what LIVE ARP and Note Repeat played.** With LIVE ARP on,
  Capture kept the pads you held instead of the arpeggiated notes you heard,
  and it kept nothing at all from a drum lane played with Note Repeat. It now
  keeps the arp's notes and each repeated hit, as recording already did.

## [0.0.17] — 2026-10-09 (test build, not in the Schwung catalog)
### Added
- **Sound on the Mirror page.** Recordings made with **Record** now carry the
  device's sound along with the picture. The page starts muted; **Unmute** plays
  the sound in the browser too. It is the full mix at a fixed level, so it does
  not follow the volume knob.
- **Bluetooth MIDI, on units that have a Bluetooth radio.** A stock Move has
  none, and nothing changes there: no new menu row, nothing running. On a Move
  rebuilt around a board with onboard Bluetooth, a paired Bluetooth LE MIDI
  device works like one plugged into USB-A — its notes and controllers arrive
  as external MIDI, and whatever dAVEBOx sends to external MIDI also goes to
  it. Pairing is done over SSH with `bluetoothctl`; a trusted device reconnects
  by itself. SysEx is not carried.
- **Bluetooth On/Off** in the settings menu, after Move Settings (only on a
  unit with a Bluetooth radio). Off powers the radio down; the choice is
  remembered across launches.

### Changed
- **The launch screen reads "Schwung base: 1.7.3".** It still said 1.5.0, though
  this build has been brought up to 1.7.3. Modules that ask for a 1.6 or 1.7
  host now load.

### Fixed
- **An exported Live set gives its clips a color.** Clips were written with no
  color, and Live could refuse the bundle with "cannot convert to i: color".
  Each clip now takes its track's color.
- **The quick start matches the device again.** It still described switching
  track with Shift + a bottom-row pad, opening TRACK CONFIG with Shift +
  Note/Session, and turning the jog to change bank. All three now go through the
  bank map.
- **Quit always returns to Move.** With dAVEBOx chosen in the boot picker (which
  makes it the boot default), quitting a session started from the Tools menu
  came straight back up in dAVEBOx, while quitting one started at boot went to
  Move. Both now go to Move. The boot default itself is left alone.
- **Capture takes external MIDI on a Move track.** Notes played from an external
  keyboard on a track with a Move instrument were never kept; Capture now takes
  them like notes played on the pads.

## [0.0.16] — 2026-10-08 (test build, not in the Schwung catalog)
### Added
- **Fingers on the Mirror page**, for making videos. The device drawing shows a
  translucent fingertip on each pad, step, button and knob as it is touched or
  pressed, fading half a second after you let go. Turning a knob or the jog adds
  an arrow for the direction; a jog click adds a dot and a spreading ring. The
  **Fingers** button on the page turns it off.

### Changed
- **Shift + a bottom-row pad no longer switches track.** The bank map's track
  pads do that now (hold or click the jog, tap a track); Shift + jog still
  walks the tracks. The bottom row no longer lights in track colors while
  Shift is held.
- **The DRUM LANE bank has its own pad look**, so the pads show whether you are
  on DRUM LANE or ALL LANES. On DRUM LANE the selected lane is the track's
  color, lanes with hits are light grey and empty lanes dark grey, and the
  velocity pads are dim track color. Every other bank looks as before.

## [0.0.15] — 2026-10-08 (test build, not in the Schwung catalog)
### Added
- **The bank map from anywhere.** Hold the jog inside a menu, TRACK CONFIG, a
  module's editor or the AUTOMATION screen and the bank map comes up over it;
  tap a pad to jump straight to that bank, or let go to stay where you were.
- **...including a Move instrument's own editor.** Hold the jog there and the
  map shows over Move's screen; pick a bank to leave for it, or let go and
  Move's editor is back as it was. A short click is still Move's — it lands
  when you let go.
- **Track pads on the bank map.** While the map is up, the top two rows of
  the right-hand pads are the eight tracks (1–4, then 5–8), each in its
  color with the current one blinking. Tap one to switch track; the screen
  flashes its number and what it plays. Holding the jog, the map stays up
  for a bank tap next; clicked open, it closes on the track.

### Changed
- **Transpose-type bank knobs feel like their macro.** Note Offset, the Harmony
  intervals, Pitch Feedback and Pitch Random step at one steady rate on their
  own knobs, however fast you turn.
- **A jog click inside those screens lands when you let go,** not when you
  press — that is what lets a hold mean something else. On the overviews and
  bank pages nothing changes: the map still appears the moment you press.
- **Volume, pan and mute glide** instead of stepping: smoother fader and pan
  moves and automated levels, and a short fade on mute — on instrument tracks
  and Move tracks, and on the master volume.
- **A hot mix rounds off instead of popping.** Levels that sum past full scale
  are soft-clipped once rather than hard-clipped at each stage.
- **Fewer clicks on Move tracks.** A momentary gap in a Move track's audio is
  smoothed over instead of played as silence, and out-of-order audio packets
  are put back in order.
- **Transpose-type knobs are easier to land on:** integer knobs with 17–48
  values (±12, ±24) take four detents per value, in the module editor and on
  macros alike.
- **Lists sort the way you read them:** file browser, instrument picker and
  user presets ignore upper/lower case and count "9" before "10".
- **The screen is sent as whole frames,** so moving graphics no longer tear.
- **A project switch is picked up sooner.**

### Fixed
- **AUTOMATION stays a screen.** With nothing automated in the clip, pressing
  the jog there closed the list and left the old bare card, which needed
  another click to get back. Clearing everything from the list's last row did
  the same. Both now leave you on the screen.
- **Mini-JV plays on every track.** After a project loaded, an instrument that
  listens on one fixed MIDI channel (Mini-JV, and others that declare one)
  was silent on every track but the first: the host forwarded notes on the
  track's own channel. It worked when freshly picked and went silent on the
  next load.
- **A saved instrument keeps its knob, not where an LFO had pushed it.** With
  an LFO running on a parameter, saves (project, snapshot, user preset)
  recorded the LFO's momentary value as the knob.
- **A two-way switch flips back when you turn back** without lifting your hand.
- **A trigger knob held and turned slowly fires once,** not twice.
- **An instrument started by a button on its own page responds at once** (it
  could lag up to half a second after a quiet spell).
- **A module's own page can ask for text** (a search box) in the module editor.
- **Notice text sits in the middle of its box,** not a row high.
- **Back on a keyboard only cancels the keyboard.** In the module editor,
  cancelling Save As or a rename with Back also backed you out of the screen
  you were on.

## [0.0.14] — 2026-10-06 (test build, not in the Schwung catalog)
### Fixed
- **A step's parameter lock lands on its own step.** A lock on a Schwung
  instrument or effect parameter (and on a track or bus level) was heard one
  hit late: the value reached the instrument just after the step's note had
  been sent. dAVEBOx now sets the parameter itself, ahead of the note — on
  swung steps too.
- **A lock on one of dAVEBOx's own bank knobs lands on its own step.** NOTE
  FX, HARMONIZE, DELAY and SEQ ARP knobs, and the two playback directions,
  were one step late in the same way. The engine now applies them as it makes
  the step's notes. Locks on MACROS are unchanged.
- **Playing an automated bank knob no longer changes the clip's own setting.**
  Each value playback sent used to be stored as the clip's setting (and marked
  the project as changed). The clip now keeps the setting it had; Stop still
  returns the knob to its resting value.

### Changed
- **Stop is lighter on the audio engine.** Stopping the transport sent 2,048
  note-offs into each sounding instrument in a single audio frame — longer
  than the frame allows. It now clears only the MIDI channels the tracks use
  (and still sends All Notes Off everywhere). The panic gesture is unchanged.
- **Less work for the screen while automation plays.** The screen no longer
  asks the engine for automation values on every update once the engine is
  writing them itself — now also with automated bank knobs in the project. An
  automated bank knob's value on screen follows the sound a few hundredths of
  a second behind.

## [0.0.13] — 2026-10-06 (test build, not in the Schwung catalog)
### Fixed
- **A module can no longer crash the Move when you leave its project.** An
  instrument that finishes shutting down in the background (Clementine XT
  does) crashed dAVEBOx every time its project was switched away from — and
  on the next start, if that was the project it opened on. The host now keeps
  a module's code loaded after unloading it.
- **Changing a track's type takes its hidden data with it.** A melodic
  track turned into a drum track kept playing its clips' recorded aftertouch;
  a drum track turned melodic kept its repeat groove, which came back if the
  track was ever a drum track again.
- **Baking a clip whose loop doesn't start on page 1 keeps its automation.**
  The notes moved to the start of the baked clip but the automation was left
  pointing at the old position, so the parameter sat at one value.
- **Tap Tempo flashes its pad again.** Every tap set the tempo and then hit an
  error, so the pad never flashed and the screen did not redraw.
- **Moving a scene row keeps each clip's direction.** A reversed or ping-pong
  clip (or drum lane) played forward after its row was cut and pasted.
- **A Conductor track turned into a drum track gives the role back.** No other
  track could become the Conductor until the project was reloaded.
- **Switching projects ends a running Performance Mode loop.** The loop from
  the project you left kept playing over the one you opened.
- **Shift + Loop in Session View only toggles the latch.** Letting go of it
  also dropped the held Performance Mode modifiers and stopped a running loop.
- **Back no longer lights for a return it can't make.** After jumping to a
  bank from AUTOMATION and then switching track or bank, Back stayed lit and a
  tap did nothing.
- **Web UI: instrument names with `<` or `"` no longer break the session
  grid.**
- **Deleting a parameter's automation frees it for another track.** The
  parameter stayed "already automated by track N" with nothing left on that
  track to delete.
- **Web UI: editing the effects of a clip that isn't playing no longer changes
  the sound of the one that is.**
- **Step velocities reload as you set them.** A drum repeat step at exactly
  100 came back as Thru, and arp step velocities of 0–4 came back as
  0/32/64/96/Thru.
- **Drum Repeat records into a loop that doesn't start at step 1.** With a
  lane looping steps 9–16, held repeats recorded nothing; with other windows
  the last hit could land outside the loop.
- **LIVE ARP with Sync off starts when you press.** It waited for the next
  grid line, exactly like Sync on.
- **Track volume no longer jumps between K1 and Shift + Volume.** In the
  instrument screens, lowering the volume with K1 and then nudging it with
  Shift + Volume (or the other way round) snapped it back to where the other
  control had last left it. Re-opening the screens also showed stale levels.
- **Session Pan / Send pages and the drum NOTE FX page keep their layout
  after you visit a module editor.** The arcs sat a pixel low and the header
  line merged into them.
- **The step velocity knob stops at 1.** It showed 0 for a step that still
  played at 1.
- **Module file browsers audition again, and selectors that change a
  module's controls refresh the page.** A module can ask for samples to play
  as you scroll its file browser, and for its page to be rebuilt when one
  control swaps the others; both requests were being dropped for most
  parameters.
- **Opening dAVEBOx onto a stopped engine no longer acts as if it was
  playing** for a moment (a needless save and a green Play light).

## [0.0.12] — 2026-10-05 (test build, not in the Schwung catalog)
### Added
- **Shift + hold Step 11 opens LIVE ARP** (melodic tracks) and holds its page
  up until Back; the knobs stay on LIVE ARP afterwards. A tap still turns LIVE
  ARP on and off.
- **The bank map: click or hold the jog to pick a bank.** The left 4×4 pads
  become a map of the track's banks — one column per group, the same on every
  track type — and the screen shows it, the moment you press. Click and the map
  opens (tap a pad to pick a bank and close it; click again or Back to close it
  without picking); hold, tap and let go to just peek. CONFIG and AUTOMATION open straight into their menus. In
  Session View the map holds the mixer modes and opens the Master, Send A and
  Send B effects directly.
- **INST on the bank map** (beside MIX, melodic and drum tracks) opens the
  track's instrument.
- **Tap through the whole map while holding the jog.** On a held map, CONFIG,
  AUTOMATION, INST and the Session FX pads wait for you to let go of the jog
  (the pad turns white) instead of closing the map; tapping a bank after one
  cancels it.

- **Report a bug (test builds).** The web manager (move.local) has a Report a
  bug page: describe the problem, pick the project it happened in, and Send —
  the logs and that project go straight to the developer. If the upload fails,
  Download gives you the same file to send by hand.

### Changed
- **An instrument's editor no longer keeps the screen busy while you look at
  it.** With a sound's parameters on screen, the editor re-read them one at a
  time, one per screen update, for as long as it stayed open — on a drum kit,
  43% of the time was spent waiting on those reads. It now reads a whole page in
  one go, about six times less often.
- **Opening a project settles sooner.** Each track's per-clip effect settings
  are now read in one go instead of one value at a time, so the longest freeze
  while a project loads went from about 330 ms to about 250 ms on the Move.
- **Switching projects freezes the screen for less time.** The first pause
  after a switch (reading which instrument sits on each track) dropped from
  about 1 s to about 0.5 s.
- **The screen spends half as long waiting on the engine when nothing is
  happening.** A stopped, quiet session asked the engine for the same few
  values on every screen update — the arp's on/latch for the Loop light, the
  metronome's beat count, and whether there was anything to save. It now asks
  once per poll, only for what can change. Measured on the Move: idle time
  spent waiting dropped from about 34% to about 17%.
- **Removing a step's last note clears its conditions.** Taking the last note
  off a held step with its pad now clears its ratchet, probability and
  iteration, as clearing the step does. They used to stay hidden on the empty
  step and come back with the next note.
- **Alt knobs switch one at a time: touch the knob and click the jog.** Res ↔
  Zoom, Shift ↔ Nudge, Dir ↔ Reverse Style (CLIP, DRUM LANE, ALL LANES),
  Rand ↔ Algo (NOTE FX, DELAY) and Rate ↔ Clock Feedback (DELAY). Only the
  touched knob changes; its cell wears the corner brackets, like Crop and
  Legato, and while you touch it the bottom of the screen shows CLK and the
  name it will switch to. Back, or touch + click again, switches it
  back. A plain jog click no longer flips these banks.
- **Editors open on knob touch + jog click, too.** Arp Steps: touch Steps (knob
  5) on SEQ ARP or LIVE ARP and click — the knob has corner brackets and the
  screen says CLK STEPS. RPT GROOVE: touch any knob and click to switch between
  Velocity and Nudge (the footer says KNB+CLK NUDGE / VELOCITY). MACROS: touch a
  macro and click to edit that macro (an empty one goes straight to choosing a
  target); Back returns to the MACROS page. A plain jog click no longer opens
  any of these.
- **ALL LANES no longer asks you to confirm.** The drum ALL LANES bank opens
  like any other bank: its knobs, Loop, double-and-fill and quantize act on all
  32 lanes straight away.
- **The jog turn no longer switches banks, and the bank column is gone.** Banks
  (and Session View's mixer modes) are picked on the bank map. CONFIG and
  AUTOMATION are screens, not banks: opening one never changes the bank you're
  on, and Back from its top level returns you exactly where you were.
- **A bank page shows while you touch a knob or the jog** — the jog click no
  longer locks it (the click is the bank map). Pages you open on purpose
  (Shift + hold Step 11's LIVE ARP, the editors, AUTOMATION, TRACK CONFIG)
  stay until Back. In Session View the mixer page shows the same way, and the
  SESSION FX card is gone from the mixer modes — the Session map's FX pads
  open the effects.
- **The Session FX list is gone.** Back from the top of Master, Send A or Send
  B returns to the Session overview.
- **Shift + Note/Session no longer does anything** (tap or hold, either view):
  TRACK CONFIG, the instrument and the Session effects are pads on the bank map.
- **New overview footers.** Track View: `CLK BANKS` `TCH EDIT` `SHFT TRK`, and
  with Shift held `JOG TRACK` `PAD TRACK`; Session View: `CLK BANKS` `TCH MIX`. A bank
  page says `CLK BANKS` while no knob is touched. `JOG BANK`, `CLK EDIT` and
  the `≡ SESS` / `≡ TRK` pair are gone.
- **Clearer small letters.** N, A, B, G, K and O in the smallest screen font
  were redrawn: N no longer reads as K, O no longer matches 0, B no longer
  matches 8.

### Fixed
- **Beat Stretch ×2 no longer deletes notes hidden past the loop end.** A
  shortened lane or clip keeps its later notes, silent past the end; doubling
  the length used to overwrite them without a word. It now says NOTES PAST
  THE LOOP END / CROP FIRST and changes nothing — crop first if you mean to
  drop them.
- **Baking a drum clip keeps every hit on its own lane.** A bake could give
  hits random pitches — even though drum lanes have no random setting — and
  then move each hit to the lane that plays that pitch, scattering the clip.
- **Fewer stuck notes.**
  - Muting or soloing a drum lane silences a long hit at once.
  - Panic reaches the instrument with SEQ ARP or swing on.
  - A note held with the track arpeggiator through a count-in is released.
  - Restart no longer drops delay-echo note-offs on a track sending MIDI to a
    Move instrument.
  - Retriggering a note releases its delay echoes that already sounded.
- **Undo covers more edits.**
  - Delete + step on a drum lane.
  - Clearing or resetting a drum clip.
  - Resetting a drum lane's effects.
  - Every action in the AUTOMATION bank, including aftertouch Delete.
  - Delete + step now brings back the step's automation locks with its notes.
- **Clearing a device snapshot really clears it.** A cleared slot could come
  back lit on the next visit and recall the old snapshot.
- **More edits are autosaved like every other edit.** Play-effects knobs, clip length, clock
  shift, nudge and track transpose were only written to disk on suspend or a
  project switch, so a power-off could lose them.
- **Step conditions survive a save on an empty clip or drum lane.** Ratchets,
  random and iteration set on steps with no notes were lost on reload.
- **A failed save says so.** If the UI settings, a snapshot or Clear Session
  cannot be written, the screen shows SAVE FAILED instead of carrying on as if
  it worked.
- **A damaged UI settings file no longer resets the project.** It used to be
  treated as a brand-new project and could switch track 1 to drum mode. Now
  only the UI settings reset, the damaged file is kept, and the screen says so.
- **ALL LANES double-fill doubles each lane's loop.** A lane looping from a
  later step doubled the wrong steps, and its loop could run past the end of
  the clip.
- **A drum track with an empty clip slot no longer crashes the host** when
  note repeat runs, a pad is recorded or released.
- **A project file that can't be fully read is never saved over.** It used to
  open blank or partial and the next edit overwrote the real file; a failed
  read could even delete it.
- **The Back button lights only when a tap does something.** It stayed lit on
  an overview resting on any bank but the first (where Back does nothing), and
  stayed dark in TRACK CONFIG, the sound editors, a bank page on screen and the
  AUTOMATION screen, where it works.
- **Leaving a module's full-screen picker returns to the page you opened it
  from.** DR32's engine picker (ENGN) dropped you on a preset page (My
  Presets, or DR32's Kit page) once a preset or kit had been loaded, and on
  other modules the return could land on the first page. The screen reader now
  also names the page that is actually shown.
- **Performance Mode repeats over MIDI DLY no longer go silent or stick.** An
  echo landing on its own note left that pitch counted as sounding, so the
  repeat stopped playing it (with a pitch mod on, the moved note stuck).

## [0.0.11] — 2026-10-02 (test build, not in the Schwung catalog)
### Changed
- **The Project menu brings you back.** Anything you open or do from it —
  Projects, Save/Load state, Clear Session, templates, Export, Host Settings,
  the Dave Box, a No on Suspend/Quit — returns to the Project menu when you
  leave or it is done. Loading a project still takes you to that project.
### Fixed
- **Switching projects no longer carries the drum lane page, drum repeat
  mode, repeat latches or NOTE FX / MIDI DLY random modes** from the project
  you left.
- **Delete + click in the track menu does nothing.** It used to reset the
  bank behind the menu.
- **Performance Mode repeats.** Short repeats no longer leave stuck notes on
  melodic tracks or go silent on drum tracks (a cut-off hit used to silence
  that drum in every later repeat). SEQ ARP tracks repeat too.

## [0.0.10] — 2026-10-01 (test build, not in the Schwung catalog)
### Added
- **Copy whole pages.** Hold Loop and Copy, tap a page, then tap another to
  paste it — keep holding Copy to paste it again, Shift + Copy cuts. Pasting
  past the end of the clip makes the clip longer. Works on a drum lane, or all
  lanes on the ALL LANES bank. Notes only; automation stays put.
- **Tap Loop to keep the loop view up** (Track View). Set the loop with the
  step buttons and jog hands-free; the Loop button blinks while it is up. Tap
  Loop again or press Back to close it. Holding Loop works as before.
- **Export a clip as a MIDI file.** A new **Export to MIDI** row on the
  track's TRACK CONFIG menu saves the clip you are on, as it plays, to a
  "dAVEBOx MIDI" folder in your user data — download it from Schwung Manager's
  Files page, or bring it back with Import MIDI. Stop the transport first.
- **Project templates.** Project Settings → **Set as Template** saves the
  project you're in — its settings, instruments, effects and track settings,
  without any clips — as the starting point for new projects. Creating a
  project then asks **Empty** or **Template**. **Clear Template** goes back to
  empty. A module the template uses that your Move doesn't have leaves its slot
  empty, and the screen says which.
- **Touch a send knob and click to open its effects.** On the MIX bank, and on
  the session mixer's SEND A and SEND B pages, touch the send's knob and click
  the jog to land in that send's effects — as Shift + click on the send in
  TRACK CONFIG does. Back returns to where you were.
### Changed
- **Back steps up through the MIDI browser.** In the file list, Back goes up a
  folder at a time (and out of a multi-part file); at the top it leaves the
  browser. Hold Back still leaves from anywhere.
- **Ableton Link is set to Tempo whenever dAVEBOx starts**, so its tempo
  follows (and leads) other Link apps without a trip to Move's settings.
- **Track Mode reads Melodic / Drums.** The TRACK CONFIG Mode row said "Keys" for a
  melodic track; it now says **Melodic**.
### Fixed
- **A new project starts truly empty.** It no longer picks up the previous
  project's automation, macros, Program/Bank, performance slots, track
  transpose or module level, and it opens in Session View (Clear Session too).
- **Undo no longer reaches into the project you just left.** Undo right after
  opening another project could write the previous project's clip into it.
- **Back from a Move track's send effects** returned to the wrong menu; it now
  comes back to that track's menu.

## [0.0.9] — 2026-09-30 (test build, not in the Schwung catalog)
### Fixed
- **Quitting works when dAVEBOx was started at power-on.** On a Move
  running Ableton's standard system, picking dAVEBOx on the boot screen and
  then quitting froze on "dAVEBOx exiting". It now returns to Schwung.
  Launching from the Tools menu was not affected.

## [0.0.8] — 2026-09-30 (test build, not in the Schwung catalog)
### Changed
- **Seq Follow is one switch for the whole device.** Hold Left or Right and
  press Play to turn it on or off; the transport isn't touched, and your choice
  is remembered. The track overview shows a small mark while Follow is on.
  Paging with the arrows while playing now pauses Follow only until you stop,
  instead of turning it off for that clip.
- **Import MIDI is a MIDI browser, on knob 8 of the CLIP and DRUM LANE
  banks.** Touch the knob and click the jog, as for Crop and Legato (it is no
  longer in the track menu). Every file plays as you land on it — in time with
  the song while the track plays — and a file with several parts opens like a
  folder; long names scroll so you can read them. Click picks a file; its card
  has Start, Bars, Resolution, Stretch, Octave, Semitone and a Scale fold on
  the knobs, and shows the file's tempo. On a drum
  track the file's sounds land on your lanes by GM or Move's layout, or on the
  lanes you tap. Loading always asks first, goes into the clip you are on (on a
  drum track, only the lanes a sound goes to) and is one Undo. Each track comes
  back to its own last file. The transport keeps running. It replaces the
  phrase library.
- **Note/Session always takes you to Session View.** From a menu, the sound
  editor, a bank or a dialog, one press closes it and lands on Session View
  (it used to go back to the overview of the view you were in). On an
  overview it still switches views, and holding it still peeks.
- **Note/Session leaves Move's own screens for Session View too.** From
  Move's instrument editor or Move Settings it now lands on Session View, as
  it does everywhere else; Back at the top of Move's menu still brings you
  back where you came in from.
- **Hold Back to go back to the overview.** One long press on Back closes
  everything you have open and returns to the overview of the view you're
  in. A tap still steps out one level.
### Added
- **The Tools menu asks before launching.** Picking dAVEBOx SA now asks
  *"Move will restart to load dAVEBOx. Proceed?"* — click the jog to go, Back
  to stay in Schwung.
- **Touch the jog to see the current bank.** Resting a finger on the jog
  shows the page of the bank you're on (the mixer page in Session View), as
  dAVEBOx Legacy did; letting go returns to the overview. Turning shows the
  bank list over it. **Jog Touch Card** in the global menu turns it off.
### Fixed
- **Back works in the snapshot picker.** It had been ignored there.
- **Leaving the MIDI browser returns to the overview.** With Jog Touch Card on,
  opening the browser with a finger still on the jog left the bank card up
  after you left it, as if locked.
- **A new project's track 1 is a drum track again.** It could open with its
  pads in the chromatic layout instead of drum mode.
- **Swing no longer drops or sticks notes.** With swing on, some notes of a
  pattern could go missing, a note could keep sounding after its clip
  stopped, and drum hits could lose their note-offs: the MIDI delay's
  retrigger (on by default) was deleting what swing was holding back.
- **Stopping the transport silences a stuck note on a Schwung instrument.**
  A note an instrument kept holding survived Stop; Stop now also sends
  All Notes Off to every Schwung instrument a track plays.
- **dAVEBOx launches on a Move running Ableton's standard system.** On
  those Moves every launch from Tools was refused, and Move came straight
  back. (Thanks to Charles Vestal.)
- **A refused launch no longer changes Move's set.** Each time a launch was
  refused, Move reopened the set in its first slot instead of the one you
  had open.
- **dAVEBOx's system library is owned by root, as Schwung's own is.** It had
  been left writable by the account Move and its modules run as.


## [0.0.7] — 2026-09-29 (test build, not in the Schwung catalog)
### Fixed
- **Updating actually updates.** Installing a newer test build over an
  earlier one kept running the earlier one: only the Tools entry changed. The
  first launch after an update now installs the new version.

## [0.0.6] — 2026-09-29 (test build, not in the Schwung catalog)
### Added
- **See your whole Move in a browser.** Open `move.local:7700/mirror` (the
  Mirror link in the manager) to see the screen large, with the whole device
  drawn underneath it: every pad and button lit as it is on the Move, the
  buttons and pads you are holding, and knob turns. **Save PNG** and
  **Record** capture the screen, the device or both, and the view shows
  whichever you pick. Dim pad colors are brightened on the page so they read
  the way they do on the hardware.
### Fixed
- **Move tracks' Volume, Pan and Sends work.** On a Move track, Volume, Pan and Send A/B did
  nothing: the track still played, but its sound never reached dAVEBOx's mixer
  because an installed dAVEBOx left Link Audio switched off. Installing or
  updating now switches it on.

## [0.0.5] — 2026-09-29 (test build, not in the Schwung catalog)
### Changed
- **dAVEBOx no longer adds a service to Move's system.** Earlier builds
  installed one that tidied up at power-on after a session was cut off. A
  restart already gives you back your own sets and settings, and dAVEBOx
  finishes the tidy-up the next time it opens, so the service is gone: the
  next launch removes it from Moves that have it.

### Fixed
- **The first launch no longer changes your Move settings.** Creating the
  first dAVEBOx project turned off Full Velocity in Move's own settings; it now
  turns it off only in dAVEBOx's copy.

## [0.0.4] — 2026-09-29 (test build, not in the Schwung catalog)
### Fixed
- **The first launch no longer refuses on some Moves.** If the boot-recovery
  step can't be installed, dAVEBOx now launches anyway and writes the reason
  to `launch.log`, where it used to refuse every launch.
- **An interrupted install finishes.** If a first launch stopped partway, the
  next launch completes it instead of starting a half-installed session.
- **When a launch is refused, `launch.log` says why.**
- **Leaving Move Settings closes Move's settings menu first.** Move's screen
  could stay on its settings menu under dAVEBOx's, and the two fought over the
  display.
- **Shift no longer sticks in Move.** Leaving Move's editor with Shift still
  held (Shift + a bottom-row pad) could leave Shift held down in Move.

## [0.0.3] — 2026-09-29 (test build, not in the Schwung catalog)
### Added
- **Move's own settings, from Project Settings.** A new **Move Settings...** row
  shows Move's settings menu (Link, MIDI sync, inputs and more) with the jog and
  Back, while dAVEBOx keeps playing. What you change there is dAVEBOx's own copy:
  Move on its own keeps your settings. Shift + Step 2 or Back at the top brings
  you back to Project Settings.

### Changed
- **Shift reaches Move's editor.** While you edit a Move instrument in Move's own
  editor, Shift + jog works there as it does on Move. dAVEBOx's own Shift
  gestures (Shift + a step, redo) still work.
- **Back at the top of Move's editor brings you back.** In Move's own
  instrument editor, Back steps out a level as before; at the instrument's main
  screen, where Back used to do nothing, it now returns to dAVEBOx.
- **The pads keep their usual colors in Move's editor.** They used to switch
  to an inverted scheme while Move's editor was open.
- **Shift + a bottom-row pad leaves Move's editor for that track.** It used to
  switch dAVEBOx's track while Move's screen stayed on the old one.
- **Dave 33 is NO, DAVID.**

## [0.0.2] — 2026-09-28 (test build, not in the Schwung catalog)
### Fixed
- **A SnapMorph lane jumps to MACROS.** On the AUTOMATION bank, Shift + click
  on a SnapMorph lane said NO EDITOR, and holding one of its steps did nothing.
  Both now take you to the track's MACROS bank with that knob marked, like a
  MIDI lane.
- **The browser's Help page shows the manual.** It showed "Documentation is
  coming"; it now shows the full manual, screens and all.
### Changed
- **A bigger, brighter header on the browser pages.** The bar across the top of
  the editor, Files, Help, Config and System is taller, and its links are
  larger and easier to read.

## [0.0.1] — 2026-09-28 (test build, not in the Schwung catalog)
### Added (pending)
- **Crop.** Touch knob 6 on the CLIP or DRUM LANE bank (knob 5 on ALL LANES) and
  click the jog: the loop becomes the whole clip — it moves to step 1 and
  everything outside it is removed, linked automation included. One Undo brings
  it back. The browser's Transform buttons have it too.
- **A Piano pad layout for melodic tracks.** Two keyboard octaves from C — the
  lower on the bottom two rows, the higher on the top two — white keys below,
  black keys between them. Shift + Step 8 now steps Scale → Chrom → Piano →
  Chord; it is also on the Layout row.
- **A CONFIG bank, first on every track's walk.** It shows the track's TRACK
  CONFIG menu at rest, in corner brackets; click to use it. Conductor tracks
  have it too. Shift + Note/Session still opens the menu from anywhere.
- **Melodic automation lanes can be longer (or shorter) than their clip.** An
  automation lane's Loop now goes up to 256 steps on a melodic track too: a
  4-bar filter sweep can run under a 1-bar clip, and a short lane repeats
  inside it. Recording and holding a step land on the lane's own length, so you
  can Clear a lane, set its length, and record into it.
- **A bank map while you turn the jog.** On the track overview, a bank page or
  the session overview, a column on the left lists every bank (or session bank)
  with the one you are on highlighted in the middle, and goes when you let go.
  On a melodic track it shows the banks in groups — IN, CTRL, SEQ, FX.
  It stays up while you turn even if the jog briefly stops sensing your hand.
  It shows bank names only.
- **Numbers turn as an arc.** An octave, offset, rate, length or count no longer
  opens a list that scrolls the opposite way to the knob: while you touch the
  knob, its cell becomes an arc that follows it. Named choices keep their list.
- **Buses on the instrument editor's Module page** — the same screen as the
  Sound menu's Buses row, for instruments that split their voices.
- **Step recording shows the tie.** Holding pads and pressing **>** lights the
  steps the note is held over in the tail color; the note's own step looks like
  any other note.
- **A copied clip takes its automation — the parts that fit.** Copying or
  cutting a clip (drum or melodic) to another track brings along automation
  of levels and dAVEBOx's own knobs, and of instrument or effect parameters
  when the destination has the same instrument or effect in the same place.
  The rest stays behind, and a notice says how many (**1 LANE NOT
  CARRIED**). A drum clip copy used to leave its automation behind entirely.
- **Drum automation loops at the pad you recorded it on.** On a drum track,
  each automated parameter now has its own cycle — the length of the pad that
  was selected when you recorded or locked it — instead of the longest lane's.
  A sweep recorded on a 12-step hat repeats every 12 steps. The AUTOMATION
  bank shows it on each row; **Loop** changes it and **Match pad** sets it to
  the selected pad. Older projects keep the timing they had.
- **The AUTOMATION bank shows each lane on its own terms.** Every row shows
  the length it repeats over (4 BAR, 13 ST, or CLIP when it follows the clip).
  With the cursor on a row, the step buttons, pages and header show that
  lane: steps colored by the value it plays (dim to bright, as in dAVEBOx
  Legacy), its own pages on Left / Right with the track overview's position
  bar, and its own playhead. Pressing a step there no longer edits notes.
- **Hold a step to edit its automation.** On the AUTOMATION bank, hold a step
  that has a value and you land where that parameter is edited — its bank, its
  instrument's or effect's page (the right pad, on a per-pad parameter), SOUND
  + CONFIG for a level, MACROS for a MIDI target; turn the knob to change the
  value on that step, let go to come back to the same row. The parameter's
  cell is marked there, and while the step is held it is highlighted and shows
  that step's value (shown only — the parameter does not jump to it).
- **Clear a lane without losing it.** A lane's options on the AUTOMATION
  bank now end with **Clear** and **Delete**. Clear removes every value but
  keeps the lane and its settings (loop, rate, scale, mode), reading **EMPTY**
  until you record or lock something new into it; it is undoable and saved
  with the project.
- **A lane jump keeps the lane on the steps.** After Shift + click on a lane,
  the step buttons keep showing that lane until you press Back, so you can
  hold a step there and set its value with the knob in front of you.
- **Recording says how long the lane is.** Every time you start recording
  automation, a notice shows **● LANE: 2 BAR** (or 13 ST) — the cycle the move
  will repeat on.
- **A project load unwraps a Dave.** Loading a project deals a Dave into your
  Dave Box and shows him full screen under a `<PROJECT> [LOADING...]` header
  while the set loads.
- **The Dave Box.** Loading a project deals you one random Dave — some are
  rarer than others — and every Dave you've ever been dealt lives in a
  jog-driven album under Settings → Open Your Dave Box, each with his
  permanent number. Launching dAVEBOx from the Tools menu shows no Dave.
- **Dave Box: the card view.** Each Dave now shows his name in big caps with
  his number and rarity beneath — and the portrait slowly pans up and down
  behind the label, so the whole image gets its moment.
- **Three more Daves join the pool.** Welcome, GILMOUR, DAVID NO, and the
  rare DAVIE JAMES DIO — 34 to collect.
- **Mute snapshots and Performance presets save with Shift + step.** Mute +
  Shift + step saves a mute snapshot and Loop + Shift + step a Performance
  preset; the step alone recalls, at once on the press, and Delete + step
  clears — the same as the Capture snapshot row.
- **Shortcut icons show what's on.** Without Shift, the Step 6 icon stays lit
  while the metronome plays (Play or Always), and in Track View Step 10 while
  fixed velocity is on and Step 11 while the track arp is on.
- **Scroll the clip window from Track View.** Shift + the top track button
  moves the four visible clips up one, Shift + the bottom one moves them down —
  the same window for every track.
- **Master FX in one gesture.** In Session View, Shift + hold Note/Session opens
  Master FX (a tap still opens the Session FX list).
- **Pads find voices in the bus voice picker.** A pad still plays and the list
  jumps to the voice it sounds; the jog click still toggles. Works with modules
  that say which notes play which voice.
- **Import MIDI.** Sound menu → Import MIDI fills a clip from a MIDI file
  anywhere in your user data folder: pick the file, pick a part (with a
  preview), then set the start bar, bars, grid and destination clip on K1–K4
  while a picture shows what lands and what is cut. Notes only, and the clip's
  existing automation is cleared; one Undo takes it all back. On every track
  but a Conductor. Playback stops while the screen is open.
- **Legato fires like a stock button.** Touch its knob and click the jog (the
  footer says CLK LEGATO, the button flashes); turning the knob no longer does
  anything, and there is no confirm to answer. It can still be undone.
- **Track View's top row is key/scale on the left and what you're playing on
  the right.** The octave and Arp labels are gone from it. The row below keeps
  only the velocity input (`Vel:Live`, right); the metronome and Fixed/Adaptive
  labels are gone.
- **Chord layout.** A third pad layout for Keys tracks (Shift + Step 8, or
  Settings > Layout): the bottom row plays eight chords in your key with one pad
  each, row 2 holds modifiers (7, 9, sus2, sus4, add9, 5) and inversion up/down,
  row 3 strums the last chord, the top row is the scale. The new CHORD bank sets
  voicing, smooth voice leading, bass and a Select mode where the chord pads only
  pick what row 3 strums; hold a chord while on it to edit that chord. Smooth
  can follow the last chord you played or stay anchored to one chord you pick.
- **See what you're playing.** While you hold notes on a melodic track, Track
  View shows them in brackets at the right of the key/scale row — the note
  (`[F#3]`) or the chord it makes (`[CMIN7]`, `[C/E]`), from the pads or an
  external keyboard. A raised dot after a chord name means it's played
  without its third. Flat keys spell with flats, the key label included.
### Fixed (pending)
- **A project too big to save now says so, and the limit is four times larger.**
  A very full project could pass the save limit and silently stop saving as you
  went. The limit is now about 1 MB, and past it a notice reads PROJECT TOO BIG /
  SAVES ON QUIT ONLY / REMOVE SOME CLIPS (quitting or suspending still saves it in
  full); once it fits again it saves as you go and says PROJECT SAVED. A save that fails to write (storage full) is retried and reported as
  SAVE FAILED / CHECK STORAGE.
- **Launching from stock's Tools menu is about four seconds quicker.** After
  Schwung's 09-26 update the launcher waited out a timeout on every launch, with
  the Tools menu still on screen and scrollable; it now moves straight on.
- **The clip transforms no longer touch notes the clip doesn't play.** On a clip
  whose loop didn't start at step 1, Clock Shift, Nudge, Beat Stretch and Legato
  acted on the first steps of the clip instead of the loop (so Shift seemed to do
  nothing, and Stretch erased notes outside the loop), and Zoom moved the loop to
  a different stretch of the clip. They now need the loop at step 1 and say so —
  see **Crop**.
- **The Chord layout's explainer card goes when you leave Chord** — by Shift +
  Step 8 or the Layout row — instead of staying on screen.
- **A fast turn across MACROS no longer opens it over the next bank.** Two
  quick jog detents past MACROS could leave its screen open on AUTOMATION.
- **Jumping to a module parameter from automation keeps the module's page as it
  is.** Holding a step on a lane for, say, a filter cutoff used to land on a page
  of plain knobs with the filter curve and envelope gone. The parameter's cell is
  now highlighted instead of carrying a small corner mark, on every page, and
  while you hold a step the page's graphics preview that step's value (the filter
  curve takes the cutoff the step will play).
- **Empty drum lanes keep their length after a reload.** A drum lane with no
  notes used to come back as one bar, at the default step size, with its pad
  note and play effects reset — so a 4-bar clip with hits only on the kick
  reloaded with every other lane at 1 bar, and a snare added later on bar 3
  never played. Every lane now keeps its length, loop, step size, pad note,
  direction and effects, notes or not.
- **A new Conductor's pads are centred on "no shift".** Its bottom-row pads used
  to drop every responding track by two octaves; the no-shift note now sits in the
  middle of the grid, so the pads reach down as well as up.
- **A track set to None opens its instrument list on a click.** The hint said
  CLK EDIT, but only Shift + click did anything.
- **One name for every note.** Middle C is C3 everywhere, as on Move — the step
  editor, the drum note box and the browser's piano roll used to call it C4.
- **Saving a mute snapshot saves the project.** A new snapshot used to wait in
  memory until something else changed, so it could be lost if you left before
  then. Deleting one already saved.
- **Holding Shift in Track View no longer lights Step 3.** Its shortcut was
  retired (the sound editor is Shift + Note/Session), so the icon and the step
  light advertised a press that did nothing.
- **Delete + jog click on RPT GROOVE resets the lane's groove** even with no
  repeat mode on. It used to reset the drum track's hidden live arp instead and
  say LIVE ARP RESET.
- **Copy + step on a drum track copies the step you're looking at.** Past the
  first page it copied, pasted onto and cut from the matching step on page 1
  instead.
- **The SnapMorph snapshot list lines up.** Snapshot names start at the same
  place whether or not they carry a pick number, and a track with no
  snapshots says NO SNAPSHOTS instead of a clipped line.
- **A Conductor's NOTE FX bank is headed C-NOTE FX,** like its other banks.
- **The AUTOMATION list stays above its hints.** It shows four rows and
  scrolls, instead of a fifth row running into the footer.
- **TRACK CONFIG's hint band sits cleanly under the list.** When the CLK EDIT /
  SHFT CHANGE hints pop up, the list shows four rows above them instead of a
  fifth row peeking out from under the band.
- **A muted or soloed drum lane's tag no longer covers the velocity.** In the
  drum overview MUTED / SOLOED now sits at the left of the second info row,
  with VEL on the right.
- **The arp step editor's header reads cleanly.** On SEQ ARP and LIVE ARP's
  step pitch page, Shift is named in the footer (**SHFT VELOCITY**, as on every
  other screen) instead of in the header over the track and instrument label.
- **Conductor C-WHEN fits its values.** Each track's Next/Now sits in its own
  box instead of running into its neighbours; drum tracks, which never respond,
  are left blank as on C-RESPONDER.
- **Exported automation repeats like it plays.** A drum parameter with its own
  cycle, or a melodic one with its own Loop, used to export once and then hold
  its last value for the rest of the clip in Live. It now repeats across the
  whole clip, at its own length and rate.
- **SOUND + CONFIG and MACROS behave like every other bank.** A track on them stays
  there through suspend, track switches and Back; opening the Sound menu by a
  shortcut no longer moves the bank (Back from it returns to where you were, never
  to STEP or to a SOUND + CONFIG card you did not choose); switching tracks from
  the card shows the new track's own bank; and working in a Move instrument's
  editor no longer resets the bank.
- **Arp octaves now join the notes the style orders.** Down, Up/Down, Down/Up,
  Converge and Diverge play across the whole octave range instead of repeating
  the phrase per octave, and negative octaves extend downward. Applies to the
  live arp, the sequencer arp and Print. Unprinted clips that use these styles
  with an octave range sound different.
- **The bank no longer snaps back to SOUND+CFG** after a Shift shortcut into
  the sound menu from a bank card.
- **Chord pads keep playing while the Chord explainer is open.**
- **A new or never-saved project no longer inherits the last project's pad
  octaves.**
- **No list wraps from the end back to the start** — the Dave Box, snapshot and
  project pickers, the tempo list and Left/Right on a menu setting stop at
  their ends.
- **A module page you can step into now works.** Some modules draw a page with
  its own choices on it (DR32's Resample page). Clicking it used to jump to the
  section list; now the click enters the page, the jog and click choose on it,
  and Back leaves.
- **A project whose song file can't be read is refused instead of loading
  empty.** Its pad in the picker is dim red; loading it keeps you in the picker
  with "CAN'T OPEN / Song file damaged" (or missing / empty), and its menu says
  CAN'T OPEN where Load would be. Rename, Color and Delete still work. Before,
  picking it silently dropped you back at the picker with nothing loaded, every
  time.
- **Switching projects no longer restarts Move.** A load swaps the project in
  place in about four seconds, including a project you just created or copied.
  A new project's first load used to bounce you back to the picker.
- **Switching projects no longer creates stray projects.** A switch could make an
  unwanted "Project 1" or "Project 2" and restart Move.
- **After a power cut, dAVEBOx comes back on the project you were last in,** not
  on whichever one you were in at the last clean exit.
- **A new project can no longer open as an empty set.** Rarely (about one project
  in a few hundred) the folder layout made Move open dAVEBOx's own data as the
  song. Creation and the launch-time repair now always put the song first.
- **Export works again.** It stopped at "EXPORT FAIL / NO TEMPLATE" because it
  looked for its templates in the wrong place.
- **The NEW PROJECT card asks its question** — "Create a new project on this
  pad?" — instead of showing a header over No / Yes.
- **If your projects can't be read at startup, dAVEBOx says so instead of
  guessing.** A "No project list" screen now offers Retry or Quit. Before, it
  quietly opened whichever project the device happened to boot into — so a
  launch you meant to choose from could land you in a project already live, and
  everything you played went into it.
- **If a project disappears out from under a session, your work is saved into it
  first.** When Move loses the project you were working in, dAVEBOx now writes
  the session into that project — the one it was loaded from — before the
  "Project did not open" screen comes up and saving stops. Everything since the
  last autosave used to be thrown away silently.
- **The Clip, Step and All Lanes banks now light their knob rings** like every
  other bank — knobs 1–4 white, 5–8 orange — so you can tell at a glance which
  encoder is which. A ring lights whenever the knob *does* something, even where
  there is no value to show, and stays dark only where there is genuinely nothing
  on it (Clip's sixth knob, and the two empty cells on a drum step page).
- **The step editor's Note and Oct knobs no longer read as dead.** Both change
  the held step's pitch, but their rings were unlit — the one case where the
  lights actively said a working control did nothing.
- **The Conductor banks light each knob in its track's color**, since on those
  three pages a knob *is* a track.
- **Editing a step from the revealed step page no longer changes the bank
  underneath.** Hold a step and turn the jog right to open its page: a knob there
  also changed and locked the hidden bank's knob in the same position (on a drum
  track, Ratchet also set All Lanes Direction), and that lock then overrode any
  later manual change. Knobs on the step page now edit only the step. A lock
  already written stays until cleared (Delete + turn that knob).

### Changed (pending)
- **Every project load unwraps a Dave, on its own.** Opening the project Move
  already has loaded when dAVEBOx starts now deals one too, and it stays up at
  least two seconds; the "PROJECT … LOADING" band over the Dave is gone.
- **The SESSION FX card shows its list.** In Session View the card past Send B
  is now the Master and Send FX list at rest, in corner brackets, like the CONFIG
  bank; click to use it.
- **Every clip transform needs the loop to start at step 1.** Shift, Nudge,
  Stretch (both ways), Legato and Zoom do nothing on a loop that starts later —
  on ALL LANES, if any lane's does — and the screen says **LOOP STARTS AFTER
  STEP 1 / CROP FIRST**. Crop puts the loop there.
- **ALL LANES knob 5 is Crop.** Velocity input (VelIn) is on TRACK CONFIG and
  Shift + Step 10.
- **SOUND + CONFIG is now MIX.** It keeps the track's level knobs (or a MIDI
  track's controllers); its click no longer opens the menu — that is CONFIG's.
- **The banks are in a new order, in groups.** Melodic: IN (Chord, Live Arp),
  CTRL (Macros, Automation), SEQ (Step, Clip), FX (Note FX, Harmony, Delay,
  Seq Arp — the order the notes pass through them), then Sound + Config. Drum:
  IN (Rpt Groove), CTRL, SEQ (Step, All Lanes, Drum Lane), FX (Note FX, Delay —
  shown under Drum Lane, since they are the lane's), then Sound + Config.
  Conductor: Clip, Step, Note FX, then RSPD (On/Off, Octave, Timing). A track
  still starts on Clip (Drum Lane on a drum track).
- **Conductor banks lose the "C-" prefix,** and three are renamed: Conduct is
  now **CLIP**, Responder **ON/OFF**, When **TIMING**.
- **CLIP, DRUM LANE and ALL LANES have their own header icons** — a clip slot,
  a drum, and a 3×3 grid — in the bank header. ALL LANES now
  blinks its icon instead of the word ALL.
- **The manual is easier to learn from.** The Quick Start is now inside the
  downloadable manual, and chapter 3 covers the basics every screen shares:
  reading the screen, how menus work, and choosing a track's sound. New pad
  diagrams show the melodic, Chord, drum and Session layouts; the chapters run in
  learning order (the Conductor moved after Arranging), and one table compares
  every kind of preset and snapshot.
- **Launch 1-bar restarts everything; every other setting stays in step with
  the song.** At Launch 1-bar a launched clip starts from its beginning — drum
  lanes now included (they used to keep the song's position) and automation
  lanes with their own Loop. At Now … 1/2 everything launches in step with the
  song.
- **Gestures are named in the footer everywhere.** Holding Loop shows
  **STEP PAGE** / **JOG STEP** pills instead of two lines of instructions; the
  SOUND + CONFIG peek and the Master FX door show **CLK ENTER**; an editor with
  no parameters shows **CLK PRESETS** (or **CLK PICK**); the repeated
  instruction lines on the NO INSTRUMENT EDITOR and WAV "No sample linked"
  screens are gone (their footers already said it).
- **Pop-up lists and notices sit over a dimmed page** instead of a blank one.
- **The track's menu is TRACK CONFIG.** The menu you open from the SOUND +
  CONFIG card (or with Shift + Note/Session) is titled TRACK CONFIG, with no
  icon in its header. The card's door reads CLICK TO ENTER / TRACK 3 CONFIG.
  The bank itself keeps its name.
- **Melodic pads start one octave up** in new and cleared projects.
- **Stop saves the project immediately.**
- **All lights go dark the moment a project starts loading.**
- **Shift + Step 2 opens Project Settings** (it was the global settings menu —
  everything in it but the Daves rows is saved with the project).
- **Project Settings is regrouped** — tempo and swing, metronome, clock, key,
  launch, MIDI in, projects, snapshots, export, exits, host, Daves — and Tap
  Tempo left it (Shift + Step 5 still opens it).
- **The Session FX list looks like the Sound menu**, with a rule between Master
  FX and the sends.
- **The Sound menu's top row reads Instmt/Dest.**
- **The Sound menu is regrouped**: the chain, then Volume / Pan / Send A / Send
  B / Buses, Presets, LFOs, the track settings, Import MIDI and Parallel. Mute
  and Solo left it — they're on the Mute button.
- **Reorder insert effects.** Shift + click an effect block to open its module
  list: **<Move up** and **>Move down** sit indented under the loaded module.
  Every module picker (effects and the Instrument list) now shows the module
  already loaded in [brackets]. The effect
  moves without restarting (a reverb keeps its tail), and its automation, macro
  knobs and preset name move with it. Works on track chains and on the Master,
  Send and Move FX buses. A snapshot taken before a move restores the old order.
- **Module Help.** A module that ships help now has a **Module Help** row on its Module page
  (the last page of its knobs, above Swap Module). It opens the module's topics: jog to pick,
  click to open, jog scrolls the text, Back climbs out and returns to the Module page. Modules
  without help show no row.
- **Holding a step says what the jog does.** A short "JOG RIGHT / Edit step" card
  appears once a press becomes a hold, and goes as soon as you turn a knob or the
  jog, or let go. The JOG STEP footer hint shows on the track overview too, not
  only on a bank page.
- **The jog opens the step page only for a step with a note.** An empty step has
  nothing to edit there, so holding one shows no card and no JOG STEP hint, and
  the jog does nothing. Press a pad while holding it and the step page is
  available again.
- **Renaming a project is instant, even the one you're in.** No more RENAMING /
  RESTARTING. A name can use any character the keyboard types, "/" included —
  the name is a label now, not the folder Move opens.
- **Loading a project is one screen:** LOADING, the project's name, and a line
  underneath saying what's happening (saving, loading the set, starting the
  sequencer). It used to pass through four screens in two different styles.
- **The project picker lights only what works there:** the project pads, plus
  Copy and Delete (and Session/Note and Back when a project is loaded).
  Everything else is dark, including the step buttons.
- **A Conductor's Sound menu is just its type and its own settings.** It plays
  nothing, so the FX slots, the mixer controls, the LFOs and the presets are all
  gone from it — they were shaping a signal that isn't there. Whatever instrument
  the track had is parked, not cleared, and comes back with all of it when you
  choose an instrument again.
- **Conductor is chosen in the Instrument picker now**, which is renamed
  **Instrument/Type**. It sits just after the Move instruments, and turning a
  Conductor back into an ordinary track is done from the same list — previously
  there was no way to reach it from a track's own screen at all. **Mode** keeps
  the two choices that only change how a track sequences: Keys and Drums.
  A Conductor keeps the instrument it had parked, so it is still there when you
  come back.
- **A track's settings are at the foot of its own Sound menu**, below a divider,
  instead of behind a **Config** door — Mode, Layout, Transpose, VelIn, Looper,
  AftTch and Parallel. Click a row to take the jog, turn to change it, click (or
  Back) to let go. One less screen to walk into and out of, and the settings still
  live in exactly one place.
- **Holding Back no longer suspends.** Suspending to Move is now one deliberate
  place — **Settings menu → Suspend session** — rather than something a long
  press can do from anywhere. Going out to Move isn't part of using dAVEBOx; that
  is what co-run is for. **Leaving is unaffected: Shift + Back still exits from
  anywhere, the project picker included.** Suspend and Quit are also separated in
  the menu now, so the row you want isn't one detent from the one you don't.

### Features (pending)
- **Instruments render in parallel.** Each track's chain now renders across
  three cores instead of one, so more instruments can sound at once before the
  audio engine runs out of time in a frame. A new **Parallel** row on each
  Schwung track's CONFIG screen switches it per instrument, device-wide; Off means that instrument renders exactly as before.
- **Modules with custom displays now draw them in the module editor.** A module
  that paints its own knob cells (e.g. MonkSynth, Hank) shows its pictures
  instead of plain dials, and a module's own pages — such as MonkSynth's Face —
  draw instead of showing an empty page.
- **A Link Audio route tells you when Link is off.** Pointing a track at a
  Link Audio route while Link is disabled in Move's System Settings now pops
  a warning saying so, instead of silence.
- **A failed launch check shows on the picker.** If the launcher's preflight
  found a problem, the project picker's footer reads "Preflight: see log".
- **Macros and mixer knobs feel like the module editor.** A macro on a
  parameter now sweeps it in the same wrist movement the module's own page
  knob takes (it used to take two and a half times the turn), whole-number
  and list parameters step the way they do on the pages, and **Shift** while
  turning gives fine control everywhere. Pan and the sends on SOUND + CONFIG
  and in the session mixer follow the same law; volume keeps its fader feel.
- **One track per Move instrument.** A Move instrument (Move 1–4) can be the
  instrument of only one dAVEBOx track at a time: in the Instrument picker a
  Move that another track already plays is shown with that track's number and
  can't be chosen. A MIDI track can still *follow* the track that owns it.
  Projects that already have two tracks on one Move instrument keep working —
  nothing is re-routed behind your back — but the picker won't add a third.
- **SnapMorph on Move tracks.** A Move track's macro can morph too: its bus
  effects and its bus volume/pan/sends move between the track's snapshots
  (the Move instrument itself lives in Move and stays where it is). If the
  track has since been pointed at a different Move instrument, the morph
  stays quiet rather than moving somebody else's bus.
- **SnapMorph.** A macro knob can now morph a track's whole sound between two
  or more of the track's snapshots. On the MACROS bank, assign a knob to
  **SnapMorph** and tick the snapshots you want, in the order you want to pass
  through them; the knob then sweeps every parameter the snapshots share —
  numbers glide, choices such as a waveform flip to the nearer snapshot's
  setting halfway across — and the track's volume, pan and sends with them
  (volume moves the way the fader does, in dB). A morph records as **one** automation lane, the
  knob's own position ("SnapMorph K4" in the AUTOMATION bank), so a sweep over
  forty parameters is still one lane to edit, mute or clear. Chain tracks
  only; swapping a module takes it out of the morph rather than guessing.
- **Resetting the SOUND + CONFIG bank.** Delete + jog click on SOUND + CONFIG puts
  the track's Volume, Pan, Send A and Send B back to their defaults and clears
  any automation on them. Inside a module editor the same gesture still belongs
  to the module, and on a MIDI track it does nothing — that card's controls have
  no default values to return to. While a take is recording, Resolution is left
  as it is — the sequencer cannot rescale notes mid-take — but arming Record
  without playing still resets it.
- **Clearing a track's macros.** Delete + jog click on the MACROS bank unassigns
  all eight macros on the track. **It asks first** — jog to choose, click to
  answer — because eight assignments are a lot to rebuild by accident, and
  **Cancel is what it starts on**, so a stray click changes nothing. Your macro
  values and any automation on the parameters they pointed at are left alone.
- **Every bank reset is undoable now.** Undo takes back a bank reset on any bank —
  CLIP, the four MIDI effect banks, ARP IN, SOUND + CONFIG and the AUTOMATION
  bank — and Shift + Undo re-applies it. Clearing a track's macros is undoable
  too. Four of these previously did nothing on Undo, or worse: resetting SEQ ARP
  or ARP IN used to undo whatever edit you had made *before* it.
  ⓘ Undo is one step deep, as it has always been.
- **Resetting a bank resets the bank you are on.** Delete + jog click now resets
  exactly the bank in front of you and clears the automation for *its* parameters
  — it used to reset four effect banks whatever bank you were looking at, and the
  pop-up now names the bank it reset so you can see what happened. Shift + Delete
  + jog click is the wider form: it puts the whole MIDI effect chain (NOTE FX,
  HARMZ, MIDI DLY, SEQ ARP) back to defaults, and leaves your notes, clip and lane
  settings, macros, sound and automation banks alone.
- **Resetting the CLIP bank now resets all of it.** Delete + jog click on the
  CLIP bank puts Resolution and Input Quantize back to their defaults along
  with Playback Dir and Seq Follow — Resolution rescales your notes rather
  than rearranging them, so the pattern keeps its step positions. Beat
  Stretch, Clock Shift and Apply Legato are one-shot actions with nothing
  stored, so a reset leaves them alone. On a drum track the resolution reset
  applies to the lane you are on.
- **ARP IN is no longer offered for automation.** Its settings belong to the track
  rather than to a single clip, so automating it could never behave predictably
  from clip to clip. It remains a macro destination, and any lane recorded for it
  in an older project is retired when the project loads rather than sitting in the
  list doing nothing.
- **Clearing now clears automation too.** Automation follows the thing it
  automates. Clear a sequence (Delete + track button) or reset a clip and its
  automation goes with the notes, instead of staying behind and still moving a
  parameter you thought you had cleared. Resetting a bank's parameters
  (Delete + jog click) clears the automation for *that bank's* parameters and
  leaves every other lane alone. Undo brings the whole thing back as one step.
  On a drum track, clearing a single lane leaves automation alone — a drum
  clip's automation covers the whole clip, so taking it would remove moves
  belonging to the lanes you kept.
- **LFOs on Move tracks.** A Move track's bus carries real effects, so it now has
  the same two LFOs a Schwung track does — find them under **LFOs** on the
  track's menu, and point them at any of that bus's effect slots. Everything
  works the way it already did: same shapes, same tempo sync, same depth and
  phase.
- **Boot straight into dAVEBOx.** dAVEBOx now appears in official Schwung's boot
  menu: hold **Back** while the screen reads *"Loading Schwung — press Back to
  change"*, pick **dAVEBOx**, and it starts without going through the Tools menu.
  The Tools route works exactly as before — this is an extra door, not a
  replacement. Leaving dAVEBOx still hands the device back to Schwung, and a
  reboot still returns to Schwung unless you choose dAVEBOx in that menu, which
  also sets it as your default. Needs official Schwung 1.3.0 or newer for the
  boot menu to exist; on older versions nothing changes.
- **Capture knob moves, not just notes.** Sweep a filter over a running loop with
  Record off, decide you liked it, and tap **Capture** — the move is written in as
  automation, in the clip you heard it in. One tap keeps notes and knob moves
  together, Shift + Capture drops both, and the Capture button now lights for
  either. Going round the loop again replaces what the last lap kept.
- **Jump from an automation lane to its parameter.** In the AUTOMATION menu,
  **Shift + click** a lane to go straight to where that parameter lives — its
  bank, the module editor's page that holds it, SOUND + CONFIG, or MACROS.
  **Back** brings you back to the menu, on the same lane.
- **Automation transforms with the sequence (Link).** Change a clip's
  Resolution, Beat Stretch it, Clock Shift or Nudge it, or double its loop, and
  its parameter automation is scaled, stretched or shifted the same way — so a
  lock stays where it sits against the notes. On drum tracks it follows the ALL
  LANES versions of those edits; a single lane's edit leaves the clip's
  automation alone. Each parameter has **Link: On / Off** in the AUTOMATION
  menu; On is the default, Off leaves that parameter's automation where it is
  whatever you do to the notes.
- **Module Menu.** A module's full parameter list is reachable again: in the
  module editor, jog to the last page (**Module**) and click **Module Menu**.
  Back from the top of the list returns you to the page you left.
- **Mode: Curve / Punch, per automated parameter.** Curve is the continuous
  envelope you have now. **Punch** makes each lock last just its own step — every
  other step goes back to where the knob sits at rest — so locks behave like
  one-step hits. Set it in the lane's AUTOMATION menu.
- **Wrap, per automated parameter.** In the AUTOMATION menu, each lane now has
  **Wrap: Carry / Reset** — Carry (the default) keeps the last value going round
  the loop; Reset puts the parameter back where its knob sits at rest until the
  first lock or recorded move comes round.
  **Smooth** reads the same way now (**Smooth: On / Off**), and both flip in
  place so you can see the setting you just changed.
- **The AUTOMATION menu shows where each parameter is set.** Scroll the menu and
  the step buttons blink white on every step where the parameter under the
  cursor has a value — its step locks, and any step a recorded move passes
  through — so you can see a lane's shape without hunting for it.
- **Holding Capture keeps Shift to itself.** While the snapshot layer is up,
  Shift no longer lights the general shortcut hints on the step buttons and
  icons — the row stays showing your snapshot slots, in both track and session
  view. Saving with Shift+step worked all along; only the lights were wrong.
- **New projects get a random key and scale again.** They had been arriving in
  A minor every time. The key was being chosen correctly all along — it was
  applied a moment before the project's state loaded, and the load put the
  defaults straight back over it.
- **Saving a snapshot blinks all sixteen steps, in green.** The confirmation
  used to be white — the same white the snapshot row already uses for a filled
  slot — so on that screen it barely registered. It now blinks green, the way
  saving a mute state does.
- **Travel: Full or Bounded, per target.** Each of a knob's targets now has a
  **Travel** row under its Lo and Hi. **Bounded** (the default, unchanged
  behaviour) keeps that parameter's own feel and stops at the range; **Full**
  spreads the range across the knob's entire sweep. Full suits a filter; Bounded
  suits anything with a few values, where a full sweep would waste most of the
  turn.
- **The on-screen knob follows your hand.** A macro knob with an inverted
  range used to draw its dial running backwards while you turned forwards; now
  the dial always rises with the knob. A knob set to a narrow range also uses
  the whole dial instead of a sliver of it. The number still reads the
  parameter's own value.
- **Shift + click a send to see what it feeds.** From a track's sound menu,
  Shift + click **Send A** or **Send B** to jump straight into that send's FX
  menu; Back returns you to the track's menu with the cursor still on the send.
  A plain click still edits the send level.
- **The count-in behaves itself.** The step buttons now flash *on* the beat
  instead of drifting out of step with the count. Two things that quietly never
  worked come with it: a note played in the last moment of the count-in is kept
  and lands on the one (external keyboards included, which were always dropped),
  and a note played during the count-in is recorded at the length you actually
  held it rather than the shortest possible note.
- **The level overlay is back on sound screens.** Shift + volume always moved
  the track's level in the sound menu and the module editors, but the card
  showing you the number never appeared there. Four other things that had gone
  quiet come back with it: the preset audition preview, the pad-tap window, the
  sound page's idle refresh, and the knob-follows-your-hand rule while a page
  is polling.
- **A macro's range applies as you set it.** Turning **Lo** or **Hi** on a
  knob's target now moves that parameter while you turn, instead of waiting for
  the next turn of the knob — so you can hear the range you are dialling in.
  The knob's own position does not move, and the knob's other targets are not
  touched.
- **A Dave in the window.** Flip **Daves** to On in the global menu (it sits
  just above Open Your Dave Box; off by default) and, while the transport
  runs, the dAVEBOx banner in Session view becomes a window: one of your
  collected Daves scrolls past behind it, top to bottom over one bar and back
  up over the next, in time with the tempo. A new Dave is dealt every time
  you press Play. Stop, and the wordmark returns. With Daves off the banner
  is a plain static header. (The old on-the-beat letter dance is gone either
  way.) The switch is remembered across projects.
- **Automation exports to Live.** An exported set now carries volume, pan and
  both send levels as clip automation, plus aftertouch on every track and pitch
  bend on Move-routed tracks (scaled to that instrument's own bend range). The
  set also arrives with two empty return tracks, so Send A and Send B have
  somewhere to go — which also means a static send level round-trips for the
  first time. CC automation, pitch bend on Schwung tracks, Schwung module
  parameters and dAVEBOx's own bank parameters do not carry: the Move set format
  has no clip-level place for a CC, and the others have no instrument in Live to
  land on. See the manual, §15.3.
- **Exported tracks say what they were.** A Schwung track is named for its
  module and, where the module reports one, its patch — `SCH-nusaw - Big Lead`.
  The placeholder instrument on Schwung, External and unmatched-Move tracks now
  arrives **deactivated**, so a clip cannot play a stand-in pad that was never
  part of the music.
- **Fixed:** every exported track was 0.61 dB loud. The mixer's volume field is
  decibels and the export was writing a normalised fader position into it.
- **One Instrument row, one picker.** The Generator row is gone from the
  sound menu. The Instrument row names what the track plays; click enters
  its editor (a Schwung generator's pages, or Move's own editor; nothing on a
  MIDI destination), Shift + click opens the picker. The picker lists Move 1-4, every Schwung generator
  by name, MIDI channels 1-16 and the tracks you can follow, in four groups
  with a line between them — choosing a generator loads it straight away.
  The sound menu's footer now says what click and Shift + click do on the
  row you're on.
- **The MACROS bank.** One step past SOUND + CONFIG on the jog: eight knobs
  you assign to any parameter of the track's sound — a synth or effect
  parameter, a level, or one of dAVEBOx's own bank knobs — drawn with the
  module editor's own widgets. A macro
  *is* its parameter: it records, locks, mutes and clears like the parameter
  itself, and the module editor shows the change. Click the jog for the
  assignment list, or Shift + touch a knob to assign just that one. On a
  track left on MACROS the knobs work from the track overview too, and a
  touch peeks the page. The assignments belong to the project and to chain
  patches; the old Sound Control → Knobs list is gone, and its mappings are
  carried over the first time you open the bank.
- **The AUTOMATION bank.** The last bank on the jog, replacing the old AUTO
  bank: a list of everything automated in the current clip with its state.
  Click the jog for the menu, pick a row for its operations — Delete, Mute,
  Smooth or Stepped, Loop (a parameter's own loop length), Rate (play the
  lane from /16 to ×16, its loop following) — or Clear clip.
  Delete + click on the card clears the clip. Every operation is one undo.
  Smooth/Stepped moved here from the module editor.
- **Switching clips lands on the new clip's resting values.** A parameter
  automated in the clip you leave goes back to rest, and if the clip you
  arrive in automates the same parameter it jumps straight to *that* clip's
  resting value rather than holding the old one until its first move comes
  round. Works whether you switch while playing or stopped, launch a whole
  row, or change Launch Quant mid-playback.
- **A Move track's sound menu has the Config door** (mode, layout,
  transpose, velocity in), like a Schwung track's.
- **"Sound Control" is "LFOs"** in the sound menu: that is what is behind it
  now that knob assignments live on MACROS.
- **The session mixer is automatable.** Turning a strip's knob while
  recording records that track's level, pan or send into its clip; a held
  automation shows the circle on the strip and the strip follows it during
  playback; Delete + touch clears it. Mute + touch still mutes the track.
- **The jog walks banks under the overviews.** On the track overview and the
  session overview an unmodified turn moves through the banks (or the mixer
  modes) underneath: the header or indicator follows, the knobs follow, and a
  click lands on that bank.
- **MIDI is a macro target.** Any track can put Aftertouch or Pitch Bend on a
  macro; a MIDI track can put any CC on one, with the standard names shown.
  They record, lock, mute and clear like any parameter. Pitch bend springs
  back to centre when you let go, and Shift + turn latches it. A MIDI track's
  SOUND + CONFIG card is Expression, Pan, Mod, Sustain and the clip's Program
  and Bank; its session strip is CC 7 and CC 10. Pad pressure now records as
  channel aftertouch in the automation store.
- **dAVEBOx's own bank settings are automatable.** Gate Time, the delay
  settings, the arp settings and the rest of the bank knobs offered as macro
  targets now record, lock, mute and clear like any parameter, and the
  AUTOMATION list names them.
- **Back keeps the bank.** Back on the SOUND + CONFIG or MACROS card leaves
  bank mode without changing which bank the track is on; the knobs keep
  working from the overview. Their knob rings light by value like every
  other bank, and a knob with automation in the clip blinks.
- **Punching Record in or out under a moving knob now takes effect at once.**
- **Module Level left the SOUND + CONFIG card.** The card's knobs are
  Volume, Pan, Send A and Send B; its bottom row is the door. Module Level
  is a macro target.
- **Timing is in milliseconds now.** The splash, the popups and flashes, the
  LED blinks and the hold gestures were counted in screen ticks, so when the
  sequencer got faster they all shortened. They are clocked now, and retuned:
  a step or Note/Session press counts as a hold after 120 ms (it was 200),
  and blinks pulse every 150 ms (they were about 250).
- **SOUND + CONFIG is a knob bank.** On its card and on the sound menu's
  screens (outside a module editor) the knobs are the track's levels: Volume,
  Pan, Send A, Send B and, on a Schwung track, Module Level. They record and
  lock like any parameter, and a circle by the value shows automation. The
  knob-assignment layer that used to sit on those screens is moving to its own
  MACROS bank.
- **The STEP bank.** Note editing is now a bank of its own — the last clip
  bank on the jog, just before SOUND + CONFIG. Hold a step there and the
  knobs are that step's Note, Oct, Leng, Vel, Nudg, Iter, Prob and Ratch;
  with no step held the bank reads `--`. One hold is one undo.
- **Hold a step, jog right.** From any screen, holding a step and turning the
  jog right reveals that step's page on top of what you were doing; turn left
  or let go to return. The footer says `JOG STEP` while a step is held.
- **Holding a step never adds a note.** An empty step stays empty until you
  press a pad while holding it (on a drum track, a velocity pad). Tapping an
  empty step still places the last note you played.
- **A held step keeps the screen you are on.** Holding a step no longer swaps
  the display for the step editor: on the module editor the knobs write
  parameter locks, on the STEP bank they edit the note, elsewhere they do
  nothing. A quick press-turn-release now edits the step instead of deleting it.
- **Eight more Daves join the pool.** Welcome SEDARIS, CARRADINE, HUDDLESTON,
  WAKELING, FAUSTINO, JOHANSEN, BROCKIE and FROST — three of them uncommon.
  47 to collect.
- **Five more Daves join the pool.** Welcome CROSBY, CRONENBERG, STEWART,
  the uncommon NIVEN, and the uncommon BANNER — don't stare into his eyes
  too long. 39 to collect.
- **Step recording.** Shift+Record with the transport stopped opens SH-101
  style step entry on melodic tracks: pads write the blinking white cursor
  step (chords too — hold several pads), `>` rests or, with pads held, ties
  the note longer; `<` steps back and erases what you just entered. Back,
  Play, or Shift+Record again leaves. One undo takes back the whole take.
- **Live Merge moved to Shift+Sample.** Shift+Record now belongs to step
  recording; the merge flow is unchanged from the notice onward. The
  Quantized Sampler moved with it: hold Shift and touch the volume knob,
  then press Sample.
- **A new Dave pool — 31 Daves.** A fully recurated set of portraits.
### Features (pending, cont.)
- **Note/Session is the way out.** From anywhere that isn't a plain overview —
  a bank view, a menu, the sound editor, a dialog, a picker — one press takes
  you back to the overview of the view you're in, however deep you were. Back
  still steps out one level at a time. On the overview it means switch/peek
  view exactly as before.
### Features (pending, cont. 2)
- **Shift + Note/Session in Session view opens the Master/Send FX list.** The
  gesture already jumped straight to a track's sound editor in Track view; in
  Session view it now jumps to the session's own effects, from wherever you are.
### Removed (pending)
- **The old CC-lane automation (the AUTO bank) and its browser band editor are
  gone; automation is the parameter store.** The eight fixed CC lanes, their
  assign mode, resting values, per-lane loops and the CLEAR AUTOMATION menu
  have been deleted, along with the CC curve editor in the browser. Everything
  they did now lives on the parameters themselves: turn any knob while
  recording, hold a step to lock it, and manage the lot from the AUTOMATION
  bank. Aftertouch from the pads is unchanged and still records.

### Fixes (pending)
- **Capture keeps what you just played.** The buffer now reaches back 8 bars,
  keeps only your latest pass over the loop, and starts afresh when you change
  track, edit a clip, launch a clip or arm Record — so a Capture no longer drags
  in old noodling. Capturing into an empty clip while playing keeps the beat you
  played on and starts the clip on the next bar, drums included. Drum captures
  now undo, and one Undo takes back a capture of notes and knob moves together.
- **Notices pop up over the screen you're on.** Confirmations like "UNDO",
  "AUTOMATION CLEARED" or "SOUND RESET" now appear as a small box on top of
  whatever you are looking at instead of replacing the whole screen, and the
  ones fired from the sound editor, which used to never show, are visible now.
- **The project picker's header reads "Select Project" instead of "dAVEBOx".**
  The wordmark told you what app you were in, not what to do — the picker's
  one job is choosing a project, so its header says so now.
- **A fresh launch always asks which project to open.** Launching dAVEBOx no
  longer sometimes reopened the project you were last in: a late report about
  the previous session's set could flash a "project did not open" screen and
  load it behind you. Nothing loads now until you tap a pad.
- **No more notes left hanging when you load a project or quit.** Opening a
  project while something was sounding could leave a synth holding that note
  flat until the next panic — and that pitch would then stay silent for the
  rest of the session. Quit and Shift+Back now stop the transport on the way
  out, so every voice is released before dAVEBOx leaves.
- **STEP bank at rest reads "Hold step to edit".** The knob cells appear only
  while a step is held; with nothing held the page shows the one line instead
  of eight dashes.
- **AUTOMATION bank: "Clear all".** The row that clears every parameter's
  automation in the clip is named for what it does (it was "Clear clip").
- **Buses sits under Send B.** In a track's Sound menu the Buses row now
  follows the send levels, before Mute, instead of trailing after Solo.
- **"SAVED" no longer writes over the last preset.** On the presets and
  patches lists a status message gets its own row at the foot of the screen.
- **A module's menu-root knobs stay live.** A module whose root page lists
  only a bank selector beside its knobs had every other knob go dead; the
  knobs now follow the page.
- **Exported automation now plays right from the start of the clip in Live.**
  When a lane's first parameter lock landed partway into the clip, the
  Ableton export used to leave Live holding that lock's value from the very
  start — dAVEBOx itself plays the lane's last value there instead, looping
  back around. With Smooth on, the glide from the last point round into the
  first now comes across too, instead of holding flat to the loop end. The
  export now matches what dAVEBOx plays.
- **Back from PROJECT DID NOT OPEN, then picking the project, now opens it.**
  It used to load nothing and bring the same screen straight back; picking a
  project from there now restarts Move into it.
- **New projects on some pads no longer open an empty Move set.** On about
  one pad in five (13, 14, 21 and 31 among them on the device it was found
  on), a brand-new project, a copy or a renamed project could open as an
  empty set because Move picked dAVEBOx's own data folder as the song. Each
  project's data folder is now named so Move always finds the song first,
  and projects already affected are repaired the next time dAVEBOx launches.
- **A project that fails to open says so, instead of quietly saving into it.**
  Occasionally Move can't open the project you picked and starts an empty set
  of its own. dAVEBOx used to carry on as if the project were open — and save
  over it. Now it shows **PROJECT DID NOT OPEN**, saves nothing, and offers
  **Retry** (opens that project again) or **Back** (to the project picker).
  The did-not-open screen also appears when Move falls back to another
  project instead of an empty set — that no longer gets silently treated as
  the one you picked either.
- **No more hang after moving faders or knobs.** A few seconds after a burst of level
  or knob changes the screen used to freeze for up to a second while the session
  saved. Saving now takes a few milliseconds and happens without interrupting you.
- **Entering notes on steps no longer needs a quick release.** The tap that puts a
  note on a step now has about twice as long to finish — a press only becomes a
  *hold* (the p-lock gesture) after a quarter-second, so an ordinary tap is no
  longer easy to miss. Dialling a lock still promotes the press to a hold
  immediately, so p-locks are as quick to reach as before.
- **Arps and MIDI delays no longer stumble on a quiet instrument.** An
  arpeggiator or MIDI delay feeding an instrument that had gone silent could
  drop or delay its first notes by up to half a second — the instrument was
  parked to save power and nothing was driving the effect's timing. It now
  starts on time. LFOs on a quiet instrument benefit from the same fix: they
  move smoothly instead of stepping, and no longer jump from a stale position
  when the next note arrives.
- **Undo and redo keep automation straight.** Redoing a step lock could bring
  it back without its parameter — and the next parameter you automated then
  played that lock. Undoing a doubled drum loop now takes its automation back
  with the notes, too.
- **Automation no longer snaps back when the loop comes round.** A clip's last
  automated value now carries through its first steps until the first lock
  comes round, instead of jumping to the first lock's value on step 1. A lock
  on step 13 and another on step 14 now stay put across the loop.
- **A drum pad hit at the very end of a count-in is recorded again.** Since
  early September it landed nowhere; it now goes on step 1, as it does on a
  melodic track.
- **Module Menu opens for modules with several parts.** On a module with
  repeated elements (parts, pads, tones), Presets > Module Menu failed to open.
- **The ALL LANES bank's knobs work again.** Since late August every knob on
  it — resolution, stretch, shift, quantize, input quantize, direction, repeat
  sync — did nothing after the "Edits will affect all lanes" OK.
- **Drum-track automation now runs the length of the clip.** It used to loop
  every 16 steps however long the drum clip was, so on a 32-step clip anything
  automated in the second half never played, and step locks landed on the wrong
  step at any resolution other than 1/16. Automation now spans the longest
  lane, and a held step locks the step you are looking at.
- **A track routed to another track shows a cross on the session mixer.** Its
  column used to be simply empty, which read the same as "not set up yet".
- **Loading a project stops the one you are leaving.** The outgoing project
  used to keep playing behind the Loading screen, and a note could be left
  hanging on a Schwung synth across the switch. Load now stops the transport
  first (and Move's, when following its clock), then saves, then switches.
- **Very large projects could lose music when saved.** A project past a certain
  size was cut short on its way out of the sequencer and written to disk
  truncated — it reopened quietly missing notes, with nothing reported. Projects
  are now saved in pieces and reassembled, so a project of any size is written
  whole; if a save can't be completed, nothing is overwritten and it is retried
  rather than a partial one being kept.
- **The session FX list follows the same display law as track banks.** It stays
  up while the session bank view is open instead of hiding until you touch the
  jog — and a jog click no longer falls through it.
- **Swapping a module in the editor now takes effect properly.** The editor kept
  believing the previous module was loaded, so its name and preset list were
  wrong — and a Save As filed the new sound under the *old* module's name. The
  knob pages now rebuild for the module you actually swapped in.
- **Save As updates the preset name on screen.** The new name now shows straight
  away instead of keeping the previous one.
- **Master and Send FX effects use the same editor as track effects.** They now
  open the labelled knob grid, and the **My Presets** and **Module** pages sit at
  the end of the jog walk where you'd expect them instead of hiding behind a
  jog-click. Controls a module hides in its current mode are folded away there
  too, and the knob rings light. Move FX inserts are unchanged.
- **Record leaves step recording.** Pressing Record during a step-record take
  now simply ends the take, instead of also arming a normal recording
  underneath it. Shift+Sample is declined while a take is open, so a Live
  Merge can no longer start under one either.
- **Key and Scale stick.** Changing either from the Settings menu now takes
  effect — picking a value used to preview it and then quietly snap back.
### Features
- **The bank walk is direct.** Inside the bank view the jog steps straight
  through the banks — no picker list, no waiting to commit. The latch border
  is gone (a held bank view is just how banks work now), and the sound
  editor's menu is left with Back, landing on its card.
- **Session view speaks the same click language.** A jog click opens the
  mixer page and keeps it on screen; the jog then walks Volume, Pan, the two
  sends, and — at the end of the walk — **SESSION FX**, a click-to-enter door
  to Master and the Sends, just like SOUND + CONFIG on a track. Back walks it
  all the way out. The jog is quiet on both overviews until you click in, and
  the jog-touch flash is retired.
- **Click the jog to open a bank, Back to leave.** From the track overview,
  a jog click now opens the bank display and keeps it on screen; Back returns
  to the overview. Touching the jog no longer flashes the bank up, and
  Shift+click is retired — one gesture in, one gesture out.
- **Menus open as overlays over the screen you came from.** A submenu — Sound
  Control, Config, Knobs, the LFO, Session FX, Slot Presets, the module browser
  — now floats in a box with the screen behind it dimmed, and a breadcrumb along
  the top names where you are: `T3 > Snd > Knobs > K1`. Opening one from another
  stacks them, each a step to the right, so you can see how deep you have gone
  and back out one level at a time.
- **Long lists open a picker instead of scrolling one value at a time.** Any
  setting with more than two choices — Instrument, Mode, the LFO's Shape, and
  Key, Scale and MIDI Channel in the global menu — now opens the list and lets
  you choose from it. Two-value settings still toggle in place, and continuous
  values (levels, times, cutoffs) are still adjusted by turning. Backing out of
  a picker leaves the setting as it was.
- **SOUND + CONFIG is a door on the bank walk, not the screen itself.** Jogging
  onto it offers "click to enter"; the click opens the menu, and turning the jog
  carries on through the banks as it does anywhere else. The knobs still control
  the track's assignments while you are on it. Once open, the menu stays up
  until you leave it — it no longer disappears when you stop touching the jog.
- **Shift + Note/Session goes somewhere, rather than toggling.** A tap opens the
  track's Sound + Config menu from wherever you are — including out of a menu
  several levels deep, in one press. Holding it goes straight to the track's
  instrument instead, and leaving the instrument returns you to whatever you
  pressed from.
- **Knob assignments read shorter, so they stop being cut off.** A knob's target
  now shows as `Syn>cutoff` / `FX1>mix` rather than `synth: cutoff`, and the rows
  are `K1`–`K8` rather than `Knob 1`–`Knob 8`. The old pair was long enough that
  the row label was being trimmed to fit it, and the longest assignments were
  truncated outright. The LFO title and target row use the same form.
- **Picking a knob's target names the module, not the slot.** The list used to
  read `Synth: Noisemaker`; it now reads `Noisemaker`, with a `>` showing that
  the row opens that module's parameters. When the same module is loaded in two
  FX slots, the slot appears beside the name so the two rows can be told apart —
  and only then. The LFO target list works the same way.
- **Shift + Volume adjusts the active track's volume — everywhere.** Track
  View, Session View, and the sound editor all share one rule now: the Volume
  knob alone is always Move's master output (including in the sound editor,
  which used to take it over for the on-screen level), and holding Shift makes
  it the active track's level. The level is saved when Shift is released. A
  MIDI-routed track sends standard MIDI volume (CC 7) on its channel.

- **The track overview header no longer repeats the track number.** The track
  row on that screen already shows which track is active; bank cards keep the
  `Tr<n>` prefix, since they can hold the screen with no track row in sight.

### Fixes
- **A count-in take stops at the bar again.** Recording armed from stopped
  keeps the wait-for-the-page-edge stop; the instant punch out now applies
  only when recording was punched in during playback.
- **Record is a punch during playback.** Pressing Record while the transport
  runs starts recording the moment you press — no more waiting for the next
  bar — and pressing it again stops it just as immediately. Recording from
  stopped keeps its count-in, and an empty clip still sizes itself in whole
  pages.
- **The module editor's header names the module, not the preset.** The
  breadcrumb reads `S1 > NUSAW` again instead of the loaded patch name.
- **Touching a knob in the module editor highlights its parameter again.** The
  header names the param the moment your finger rests on the knob, before any
  turn — the pre-1.0 behaviour, restored.
- **Sequencing controls actually work while editing a Move synth.** During
  Move co-run, Play, Record, Sample and Loop were silently going to Move
  instead of the sequencer (a stale constant), and Shift belonged to Move
  too. Now the sequencer keeps pads, steps, transport and its Shift gestures
  under Move's editor; Move keeps its screen, the eight knobs, the jog, Back,
  the track row, Mute, and Copy/Delete for drum-rack editing.
- **Double-and-fill can no longer half-work.** With a loop window set on a
  long clip, Shift + Step 15 could say "LOOP DOUBLED" on screen while the
  engine refused the doubling — leaving the display and the playing loop
  disagreeing about the length. Both sides now agree: when it doesn't fit,
  it says CLIP FULL and changes nothing.
- **Knobs in the sound editor no longer snap back.** Turning a parameter —
  in the editor's own pages or a module's hosted canvas — could occasionally
  lose the change under the hood while the knob briefly showed it, and the
  display would then jump back (first documented on the Junologue Chorus).
  Every change is now read back and re-sent until the engine confirms it.

### Features
- **Settings values stop at the ends of their lists.** In the Settings menu and
  the track screens (Config rows, the Instrument picker), scrolling a value no
  longer loops around from the last option to the first — overshooting a scroll
  can't land you on the opposite extreme any more.
- **The project screen is fully its own surface.** While it's open, only its
  controls do anything: pads pick projects (they no longer also play the loaded
  instrument), the jog navigates, Back closes, and hold-Delete / hold-Copy work
  the project gestures. Everything else — the menu, transport, knobs, steps,
  track buttons — is ignored until you leave, so nothing can poke the loaded
  project from behind the screen.
- **The project screen wears the dAVEBOx wordmark.** It's the first thing you
  see after loading, so its header now always reads "dAVEBOx" — with the real
  lowercase letters — on every project screen: the picker, a project's menu,
  the color list, and the copy/delete/rename prompts. Each screen's title
  moved into the body.
- **The sound editor is now a bank.** Turning the jog right past a track's last
  parameter bank lands on **SOUND + CONFIG** — the same screen Shift + Note/Session
  opens, with the instrument, effects, sound control and config. Keep turning to
  move down its rows; turn left past the top row to return to the bank you came
  from. Click and Back work as before. Instruments and effects can now be edited
  without leaving the track's banks. (Conductor tracks keep their own five banks.)
  On SOUND + CONFIG the sequencer underneath behaves exactly as on a standard
  bank, whichever bank you scrolled in from: pads wear their normal track
  colors and play notes, steps show and edit notes — the AUTOMATION bank's
  special pad, step and screen behavior applies only while you are actually
  on AUTOMATION. Its top level also keeps the banks' display rhythm: release the
  jog and the screen falls back to the track overview, touch it to bring the
  screen back — sound mode stays active underneath, and deeper screens (a block
  editor, presets, config) stay up on their own.
- **One header across the whole browser interface.** A slim ribbon at the very
  top carries the dAVEBOx name and the links to Mirror, Files, Help, Config and
  System — the same set, in the same order, on the editor and on every one of
  those pages, so moving between them feels like one app instead of a jump to a
  different site. The links left the editor's crowded toolbar to get there.
- **The clip grid shows six rows and gives the rest to the piano roll.** It used
  to take up to a third of the window height whatever was in it; the roll now
  gets that space back, and the remaining scenes scroll.
- **The header's clip badge is gone.** The session grid already highlights the
  selected clip and the piano roll *is* that clip, so it was saying a third time
  what two things on screen already showed.

### Fixes
- **You can tell the loaded project from the selected one again.** On the project
  pads both were flashing white, which made them impossible to distinguish. The
  loaded project now sits steady white and never blinks; the pad you have
  selected pulses in its own color. When they are the same project, that pad
  pulses white against its color.
- **Launching from stock's Tools menu no longer pauses a few seconds.** The
  launcher was waiting up to four seconds on a save request the returning host
  didn't answer; it now checks first and skips instantly when there's nothing
  listening, so the launch is quick every time.
- **Launching from stock's Tools menu answers the first click.** It always
  did launch on the first click, but for about nine seconds nothing changed
  on screen and stock's menu stayed live, so it felt like it needed three.
  The launcher now asks stock's UI to save and exit first, puts the splash up
  as soon as it has gone (about half a second), and only then asks Move to
  save the song. It also no longer waits five seconds for a stock UI process
  that had already exited.
- **A white project can no longer be mistaken for the loaded one.** White is
  reserved for "this is the open project" in the picker's pad grammar, so a
  project that had picked white as its own color sat there looking current
  even when it wasn't. White is off the palette now, and any project that had
  it falls back to blue. New projects also get a round-robin default color
  by pad position instead of all starting blue.
- **The automation lane opens when you click a CC button.** It was opening but
  drawing nothing — the lane's canvas could end up with no size at all, so you
  got an empty strip that looked exactly like a button that did nothing.
- **The step-edit row no longer disappears as the page loads.** The level ribbon
  and the session grid fill in after the piano roll has already sized itself, and
  the roll did not re-measure — so its bottom row, the step editor, got clipped
  out of sight behind the VELOCITY header. The roll now follows its own box
  whatever changes it.
- **The Snap/fit control no longer covers the step row.** It was floating over
  the right-hand end of the step-edit band at the bottom of the piano roll,
  hiding those cells and swallowing clicks on them.
- **The BPM box no longer clips its own number.** Everything in the toolbar was
  allowed to be squeezed when the bar got full, and the number input was the
  first thing to lose width.
- **A calmer top bar, and zoom where you're looking.** The four H/V zoom buttons
  are gone — the drag strips along the top and left edges of the piano roll, and
  Ctrl+wheel, already did the same job. **Fit** and **Snap** moved onto the roll
  itself, bottom-right, fading in as you point at it. Double-clicking either
  zoom strip now fits too.
- **Vertical zoom is an up/down drag.** It read left/right movement on a strip
  eighteen pixels wide, which left nowhere to drag. Both strips now work the
  same way: drag down to zoom in, up to zoom out.
- **Sound editing got wider and simpler.** An instrument's own editor now fills
  the page instead of a 620-pixel column — obxd and Osirus both need about 980
  pixels and were being clipped. Its card header now carries a **Custom UI /
  Generic** switch (clearer than the old "panel / controls") and the **open in
  tab** link, which used to sit below the editor where you had to scroll past
  the whole thing to reach it.
- **Generic controls are collapsible banks.** Opening one group of parameters no
  longer replaces the card and leaves a breadcrumb as the only way back: every
  group is a section you expand or collapse, as many at once as you like, with
  the others still on screen.
- **One row of chips on the Sound page.** The clip chips no longer ride above
  the track chips there — two rows of eight colored chips doing different jobs
  read as one confused control. Clip launching stays on the Mixer and the
  sequencer; the Sound page keeps the track chips.
- **The Help page now holds the manual.** It was an empty shell; it now carries
  the full dAVEBOx manual and the quick start, split into one page per chapter
  with a topic index and working cross-references. It reads off the device
  itself, so it works with no internet connection — and it is generated from
  the manual at install time, so it can never fall behind the build you are
  running.
- **Instruments' own editors now actually appear.** An instrument that ships
  its own panel (like OB-Xd) shows it on the Sound page — a timing bug decided
  "no panel" before the instrument's identity had loaded, so hardware always
  got the generated controls. A small panel/controls button on the instrument
  card lets you pick either, and it remembers your choice per instrument.
- **Track chips on the Sound page.** Eight colored track buttons above the
  signal path switch which track you're sound-editing without leaving the
  view.
- **Ribbon and header gestures do what they look like.** In the browser
  editor, dragging a level bar on the mini-mixer ribbon no longer throws you
  into the Mixer on release — the track number is the Mixer link now. Clicking
  a track header opens that track's Sound view (it used to mute the track);
  sequencer mute/solo moved into the track's gear menu, and the header badges
  still show their state. A conductor track now says "Conductor" wherever
  instruments are named — its instrument setting never did anything.
- **The browser editor is now the whole page.** Opening `http://move.local:7700`
  lands directly in the dAVEBOx editor — no more Schwung tabs, module store, or
  "Connecting to the Move…" hang. While no session is running, the page says so
  and opens the editor automatically when one starts. A live view of the Move's
  screen is at Mirror, and Files / Help / Config / System keep their pages.
- **The browser editor keeps up.** Updates from the device now arrive as small
  changes instead of the whole project every time, and the connection is
  compressed — editing over WiFi stays responsive during playback.
- **Connection pill.** The editor's header now shows the link state at a
  glance: Live, Reconnecting, or "dAVEBOx not running" (the session was left
  while the page stayed open). Press ` to open a diagnostics readout.
- **A Mixer view in the browser.** The editor gained a view switcher —
  Sequencer, Mixer, Sound — sharing one selected track. The Mixer shows all 8
  tracks as strips: what each one plays (the instrument's name, "Move 2",
  "MIDI"), a level fader with unity at 1.00x (double-click resets), pan with a
  sticky centre, both sends, and audio mute/solo. Turn a knob on the Move and
  the strip follows; drag a fader in the browser and the audio changes — and
  the change is saved with the project.
- **Each view shows only its own tools.** The sequencer's draw/select/erase
  tools, zoom, snap and undo buttons now leave the header in the Mixer and
  Sound views instead of sitting there doing nothing.
- **Track headers name the instrument.** The sequencer's track headers now
  read "5 - OB-Xd" or "1 - Move 3" instead of routing shorthand, and a
  dead track-settings row that no longer did anything is gone.
- **The Sound view follows the hardware.** Turn a knob on the Move while its
  track's Sound page is open in the browser and the control moves with it.
- **The Mixer says when it's still syncing.** Strips show "…" and disable
  their controls until real values arrive, instead of briefly showing
  defaults that look like data.
- **A level ribbon lives under the session grid.** Eight slim cells — one per
  track, in its color — each with a level bar (notch at 1.00x), audio
  mute/solo, and the track number. Drag a bar to trim a level without leaving
  the sequencer; double-click for unity; click the cell to open the full
  Mixer on that track. Collapsible from its left edge, and it remembers.
- **Clips stay launchable from the Mixer and Sound views.** A row of clip
  chips (track colors, ▶ on the playing one, a dashed ring while queued)
  sits above both views — click a chip to launch that track's playing or
  first clip, so performing never requires jumping back to the sequencer.
- **The views connect through the music, not just the switcher.** In the
  browser editor, clicking an instrument name in the Mixer opens that track's
  Sound view; double-clicking a track header in the sequencer does the same
  (its gear menu also gained Open in Mixer / Sound); the Sound page's title
  takes you back to the sequencer, and its level readout opens the Mixer with
  that track's strip highlighted. View switches crossfade, each track's Sound
  page remembers where you scrolled it, and the address bar tracks the view —
  so the browser back button steps between views and a phone can bookmark the
  Mixer directly.
- **A Sound view in the browser.** The selected track's instrument and effects,
  laid out the way the signal flows, each editable with real knobs and preset
  browsing. An instrument that ships its own editor page (like OB-Xd) appears
  as that editor; everything else gets controls generated from what the
  instrument declares. The track's audio strip sits at the right edge, same as
  on the device's own track screen.
- **The menus all look like the same app now.** Several screens had drifted onto
  different layouts — the Settings menu used a different typeface for its title
  and its rows, the project screens drew their own list that didn't match any
  other, and the sub-screens under a track's settings were set in a lighter font
  than the screen they opened from. They now share one look: the same header
  bar, the same rows, the same highlight, the same scrollbar. **Along the way
  three pieces of text that ran off the right-hand edge of the display are
  fixed**, including a track sub-screen whose title read "TRACK 5 - SOUND C".
- **The project screens are one screen.** Opening Projects now shows the
  project that's selected — its name, and Load / Rename / Color — instead of a
  page of instructions. Tapping any pad switches to that project's screen, which
  is how it already worked; there's just nothing in the way now. On the project
  you already have open, Load is replaced by a **(Current)** marker and a
  **Resume** item that puts the picker away and drops you back in. If the
  project you had last is gone, the screen simply says **Select project** until
  you pick one. **Rename** and **Color** both open a screen, so both show a
  `>` — Color no longer shows its value on the menu itself. Copy and delete are unchanged — hold the button and tap, the same as
  Move's own sets.
- **The sound editor's knobs now say what they do.** Outside a block's own
  parameter pages the eight knobs drive the slot's knob assignments, and until
  now nothing on screen told you which was which — you turned one and listened.
  **Touch a knob** and a card names the block and parameter it drives
  (`SYNTH` / `CUTOFF`), or says `UNASSIGNED`; **turn it** and the card shows the
  value live. **Shift + touch** goes straight to assigning that knob, instead of
  walking down to Sound Control → Knobs… and finding its row.
- **Those knobs now turn at full resolution, and every one feels the same.**
  They used to hand the turn to the effect chain, which sized each step by
  whatever the module declared — so a parameter declaring a coarse step had only
  a handful of usable positions, a wide-range one crawled, and turning fast
  moved *less* than turning slowly. Now every knob sweeps its whole range in
  the same gesture whatever the units, fast turns move proportionally, and a
  change of direction takes effect immediately. A continuous parameter takes the
  same full turn as a fader in the session mixer, so knobs feel the same
  everywhere in dAVEBOx; whole-number parameters keep their own steps (an
  eight-voice count is two clicks a voice), and picking from a list takes four
  clicks so a brush can't change it.
- **The whole session reads as dAVEBOx now.** Launching dAVEBOx SA opens on
  the dAVEBOx artwork (with a small "Schwung base: x.x.x" note so you can
  always see which Schwung it's built on). The artwork lives there and only
  there: from the moment you pick a project until the sequencer is ready,
  the screen simply says **LOADING** and the set's name — one continuous
  message, no second splash anywhere.
- **dAVEBOx SA now has its own project workspace — your Move sets are never
  touched.** Launching a session sets your Move sets aside untouched and brings
  dAVEBOx's own projects in; leaving (or simply rebooting, even after a power
  cut) puts everything back exactly as it was. The first launch creates
  Project 1 for you, already wired the way dAVEBOx needs — every
  project is born from the same correctly-wired template, so channel setup is
  nothing you ever think about. Samples, presets, patches and modules stay
  shared with official Schwung; only the sets/projects are separate worlds.
- **Projects live on the pads, inside dAVEBOx.** Open the picker any time
  with **Settings menu → Projects...** or **Shift + Step 1**: one pad per
  project (blue; the open one pulses), tap to open (~2 seconds), tap an
  empty pad for a new correctly-wired project, hold Copy to duplicate onto
  an empty pad, hold Delete and tap twice to remove. A fresh launch opens
  ON the picker, and Move's own set screens never appear anywhere.
- **A fresh session waits for you to choose — nothing loads until you pick.**
  dAVEBOx used to open your last project and put the picker on top of it; now
  it comes up with the picker and an empty, silent sequencer, and the project
  only loads once you select it. Tap the pulsing pad (or **click the jog
  wheel**) to carry on with the one you had open, or tap any other to open
  that instead. Back does nothing while you're choosing — there's nothing
  behind the picker — and Shift + Back still leaves dAVEBOx.
- **dAVEBOx now shows only the effects the host it's running on actually has.**
  On the dAVEBOx host you get four insert FX per chain plus both Send buses; on
  official Schwung, which has two inserts and no sends, those extra rows are
  hidden instead of appearing and quietly doing nothing when you turn a knob.
- **In a standalone session, Quit hands the device back to stock Schwung.** When
  dAVEBOx has been launched as its own session — it *is* the session, rather than a
  tool you opened from the menu — Quit saves your work and returns the device to the
  official Schwung install, which is what Back already does there. Opening dAVEBOx the
  ordinary way is unchanged: Quit still simply unloads it.
- **Edit a track's sound without leaving dAVEBOx — `Shift + Note/Session`.** One
  gesture, and where it lands follows the track's route: Schwung tracks open a
  new sound editor over the track's whole chain (MIDI FX, synth, FX 1-4), Move
  tracks hand off to Move's own editor as before. Jog picks a block and turns
  the pages, the knobs edit, `Shift` + jog jumps between sections, and picking an
  empty block opens the module list — which is how you add an effect. The pads
  and step buttons stay with the sequencer throughout, so you can keep playing
  while you dial. `Back` steps out a level at a time.

- **The sound editor follows the drum pad you hit.** With a drum module in the
  chain (DR32), playing a pad brings that drum's parameters up on screen — no
  jogging through 32 pages to find the one you just heard. Only a pad you
  physically press counts: a running pattern, or drums arriving over MIDI, never
  drag the editor around. Modules that don't offer per-drum editing are
  unaffected.
- **Presets in the sound editor.** Click the jog inside a module to reach its
  presets. Where a module has both, you pick the source first: **User Presets**
  (the ones you've saved, shared with Schwung's own preset browser) or the
  **module's own built-in presets**. Both are numbered, scrollable lists.
- **Module Menu.** The same jog-click picker now has a **Module Menu** row: the
  module's own parameter menu, opening straight on its top level. The knob
  pages only show parameters a module maps to the eight knobs, so this is how
  you reach everything else. Jog scrolls, click steps into a sub-menu or starts
  editing the highlighted value, Back steps out.
- **File and text parameters work from the menu.** Modules that load a sample
  or a kit (DR32, Breakbeat) open the standard file browser; text parameters
  open the on-screen keyboard. Anything dAVEBOx has no editor for says so and
  shows its value rather than hiding the row.
- **Presets audition as you scroll**, so you hear one before committing. Click
  loads it and takes you back to the sound pages; **Back** puts the sound you
  came in with back instead. **[Save current…]** names a patch on the
  on-screen keyboard and never overwrites — a repeated name gets a number.
  **Shift + click** a preset to delete it, which asks first.
- **`Shift` + click on the block picker swaps a block's module.** Plain click
  opens it for editing.

- **Modules with their own canvas UI now lay out the sound pages.** OB-Xd,
  Noisemaker, DR32, String Machine, Palette and others ship a designed layout —
  which knobs belong together, what order the banks go in, the abbreviations
  that fit. dAVEBOx now uses that layout where a module has one, instead of
  inferring its own, so those modules look and navigate the way their author
  intended. Everything else is unchanged.

### Fixes
- **Loading a project no longer lands you on the session mixer page.** Clicking
  the jog to load meant your finger was on the jog while the project loaded,
  and the load could swallow the moment you let go — so the session opened with
  the mixer page pinned, as if the jog were still being touched. Finishing a
  load now clears any touch it may have swallowed.

### Performance / UX
- **The Settings menu is now `Shift + Step 2`.** It was on both that and
  `Shift + Note/Session`; the latter is the sound editor now. Everything in the
  menu is unchanged.
- **`Shift + Step 3` no longer opens the instrument editor** — `Shift +
  Note/Session` is the one way in.
- **In Session View the eight knobs set each track's Schwung level** — knob 1 is
  track 1, and so on. A track layered across several chain slots moves all of
  them together; a track that isn't Schwung-routed does nothing. Levels are
  saved once you stop turning.
- **Fixed: turning a knob in Session View used to edit the focused track's
  parameters** — invisibly, since the session grid doesn't show them.
- **The Volume knob sets the chain slot's level while you're in sound mode.**
  Plain Volume, no modifier — Move's master volume is left alone until you
  leave. A read-out shows the level over whatever page you're on, and it's
  saved when you let go of the knob. *Requires the patched Schwung host; on an
  unpatched one Move's master moves too.*
- **Note/Session leaves sound mode from anywhere.** Back still steps out one
  level at a time; Note/Session drops you straight back to the sequencer no
  matter how deep you are — the same button that opened it.
- **Sound mode follows the track you switch to**, keeping the block you were
  on — so switching tracks mid-edit compares two sounds instead of dropping you
  back to the sequencer. Tracks that aren't Schwung-routed close it, since
  there's no sound there to edit.

## [1.0-beta.8] — 2026-07-21
### Performance / UX
- Additional movy-inspired UI improvements.

## [1.0-beta.7] — 2026-07-20
### Features
- **Big pop-up read-outs when you turn a parameter knob.** Turning any knob — on the track pages or in the step editor — opens a large, centred view of just that parameter: a zoomed arc/value, or a scrolling picker for choice params, so you can read what you're changing at a glance. It appears on turn (a bare touch still just highlights the name) and holds until you release.
- **Redesigned track-view parameter pages.** Graphical widgets per knob (arc and centre-tick knobs, toggle bars, option/value squares) under a chunky pixel-font header — an on-screen canvas UI whose look and font are adapted from [movy](https://github.com/DimaDake/schwung-movy) by DimaDake. The step editors match.
- **Capture — retrospective recording, like Move's own Capture button.** dAVEBOx always listens; tap Capture to keep what you just played. From a stopped empty session it estimates the tempo, sizes the clip to whole bars and plays it back; with the transport running it overdubs into the focused clip. Melodic and drum.
- **Live Merge now confirms before it starts, with a 1-bar count-in.** Shift + Record raises a notice first (so an accidental press can't wipe a take), then counts in and captures a clean take — single-track in Track View, all 8 in Session View.
- **Clearer button roles.** Capture captures, Sample bakes, Shift + Record runs Live Merge.
- **The Back button now navigates instead of just leaving.** A tap backs out one level at a time; hold Back (or the menu item) to suspend. (Needs a current Schwung host; on older hosts a tap suspends as before.)
- **One consistent feel for every knob.** Three response classes — continuous (±1 always dialable), option-pickers, and deliberate (toggles/actions) — replacing ~20 hand-tuned speeds.
- **Absolute step velocities in the arp and Repeat Groove step editors,** with a "Thru" default that passes your playing dynamics through and a Shift fine-adjust page.
- **Widget cues and bank renames.** Action knobs show "turn-either-way" chevrons, Playback Direction shows real arrows, stepped ranges show a position dot-strip; ARP IN → LIVE ARP and AUTO → AUTOMATION, with consistent headers.

### Fixes
- **Your patterns on other Set Pages are safe now.** If you use Schwung's Set
  Pages, sets on the pages you aren't currently on were treated as deleted, and
  opening dAVEBOx erased their patterns, clip settings and snapshots for good.
  dAVEBOx now recognises a set parked on another page as still there. If you use
  Set Pages, update before opening dAVEBOx again.
- **dAVEBOx tells you when it needs a newer host.** If you run a dAVEBOx build
  that expects host features an older dAVEBOx host doesn't have, the splash now
  says so instead of quietly dropping the extra effect slots and send buses.
- **The browser editor no longer shows bogus effect values on a drum track.** The
  FX panel was displaying numbers read from the wrong place — they weren't the
  lane's settings, and editing them wrote the wrong values back. It now shows
  nothing there rather than something incorrect. Melodic tracks are unaffected.
  Per-lane drum FX in the browser is a separate feature, still to come.
Lots of stability and correctness work, including: crash fixes around drum-clip copy/cut/undo, perf-mods over an empty loop, and placing a Live Merge onto an empty drum clip; stuck-note fixes (track switch, count-in, transport restart, two-pad co-run); external-MIDI recording restored on Move/Schwung/External routes plus count-in capture; Ableton (.ablbundle) export repaired; a bake-vs-live-playback parity audit; a consistency pass over every dialog and pop-up (button order, casing, "Back cancels"); NOTE FX pitch-random mode now persists; live-recording into an empty clip no longer freezes; saved performance presets survive reloads; and many smaller refinements. Full detail in the repo changelog and the technical changelog.

## [1.0-beta.6] — 2026-06-25
### Features
- **The AUTO bank is now fully functional on drum tracks.** Step LEDs show the automation gradient and a moving playhead, the per-knob automation graph rescales as you change loop lengths, and the pads stay playable while you edit — gray, with the active lane in your track color and any lane that's sounding lit dimly, while the right 4×4 block stays dark (the pads play their drum sounds and no longer select lanes on this bank). Per-lane loop length (hold Loop + step buttons **or** the jog wheel), Shift + Step 15 double-and-fill, and the rest of the per-lane loop tools all target the automation lane, exactly like melodic tracks.
- **Inserting an automation point starts from the value already at that step.** Hold a step that has no point of its own and turn a knob to add one: it now starts from the line's current (interpolated) value instead of jumping to 0, and you can turn up **or** down on that first move to place the point above or below — so new points land on the existing curve and the automation stays smooth. Works on melodic and drum tracks.
- **Automation graph shows a live playhead.** The automation graph on the AUTO bank — both the resting overview and the knob-touched param view — now draws a moving cursor showing where playback is within the lane's loop, so you can see the curve and the playhead together. Melodic and drum.

## [1.0-beta.5] — 2026-06-24
### Features
- **Mute is handed to Move/Schwung during co-run.** While co-running Move's native instruments and drum pads (Shift+Step 3 / Track Config), pressing **Mute** now mutes the *Move* instrument or drum pad you're working with, instead of being captured by dAVEBOx. While editing a Schwung chain, **Mute is the chain's bypass modifier** — Mute + jog-click bypasses the focused slot component — so dAVEBOx no longer steals it for its own track mute/solo there (in the FX picker it cedes to Move, like normal co-run). Outside co-run, Mute keeps its dAVEBOx track mute/solo behavior. (Requires Schwung with the Mute co-run group; older Schwung simply leaves Mute with dAVEBOx as before.)
- **Bank position strip in the Track View header.** The header now shows a compact "you are here in the bank chain" strip on the right — the active bank is a tall block, the others short stubs — so you can see how many banks exist and where you are as you turn the jog (like Move's Device View). It appears on both the resting track overview and every parameter-bank overview, where it replaces the old `Tr#` track-number indicator, and supersedes the old inconsistent `>>` hints. Ported from [Overture](https://github.com/m-dwyer/overture).
- **CC automation on drum tracks.** The AUTO bank is now fully active on drum tracks — record, play back, step-edit, and set resting values for CC and aftertouch lanes the same way you would on a melodic track. Per-lane loops and the automation graph work identically.
- **Clock Out — make dAVEBOx the clock master for external gear.** New **Settings → Clock Out** toggle (default **Off**). Turn it **On** while free-running and dAVEBOx sends MIDI clock and start/stop out the USB-A port, so external synths and drum machines lock to dAVEBOx's tempo and transport. When **Clock Follow = Move**, Clock Out is automatically suppressed (Move's own MIDI Clock Out handles external sync) and the row shows **—**, while your On/Off preference is remembered.
- **Live arp & delay keep their groove while following Move.** With **Clock Follow = Move**, holding pads to arpeggiate or using tempo-synced delay while the transport is stopped now keeps running at Move's tempo instead of freezing — and dAVEBOx now reads its tempo from Move's clock automatically, so the BPM display matches Move without setting it by hand. (Pressing stop still stops dAVEBOx's sequencer, as before.)
- **Clock Follow — lock dAVEBOx to Move's transport.** New **Settings → Clock Follow** toggle (default **Off** = unchanged free-running behavior). Set it to **Move** and dAVEBOx follows Move's MIDI clock and tempo instead of its own — BPM shows **Move** and Tap Tempo is disabled — so the two stay phase-locked. dAVEBOx's **Play** now starts/stops *Move's* transport (and dAVEBOx follows it), so a single Play press launches both from the same downbeat; arming **Record** while stopped starts Move and counts a one-bar lead-in on its clock before recording. If Move's clock stops, dAVEBOx stops with it.
- **Save state asks first.** Choosing Save state from the Global Menu now shows a confirmation (with your current snapshot count) before it saves, so an accidental click can't overwrite your work.

### Fixes
- **Fixed a crash when clearing a clip with a drum track in the set.** With a drum track present, clearing a clip (or making almost any edit afterward) could crash the Move. Empty drum clip slots are now skipped when saving the set's state instead of being read as if they held data.
- **ALL LANES edits all wait for the confirmation now.** The ALL LANES drum bank asks you to confirm before it changes all 32 lanes — but only the knobs used to wait for that; the Loop button (loop length and loop window), double-and-fill (Shift+Step 15), and quantize (Shift+Step 16) could edit every lane before you'd confirmed. Now all of them wait, the "Edits will affect all lanes. Proceed?" screen appears the moment you open the bank, the gated Shift+Step shortcut buttons stay unlit until you confirm, and holding Loop no longer slips into the length view — so nothing implies an edit took effect early.
- **Track mode menu shows Conduct, not Cond.** The abbreviated label in Track Config → Mode has been expanded to the full word.
- **Switching tracks with Shift + jog stays on the track overview.** Holding Shift and turning the jog to change tracks no longer flips the screen to the active parameter bank — the OLED keeps showing the track overview as you move. (Holding Shift on the NOTE FX bank also no longer pops a preview; that was a leftover from a removed feature.)
- **Clips you've left off stay off.** A clip that has notes but isn't playing no longer springs to life on its own — scrolling between tracks, or pressing Play, only auto-starts a track's focused clip if that clip is empty. And Shift + clip pad in Session View now *opens* a notes-clip in Track View for editing without turning it on (while stopped); empty clips, or any clip while the transport is running, still launch. To turn a clip on, tap its clip pad in Session View or its clip side button in Track View.
- **Metronome mode reads the same everywhere.** The Track-View status indicator now shows the same names as the menu and the Shift+Step 6 popup — Cnt-In / Play / Always — instead of the older Count / Rec / Rec/Ply.
- **Knob lights no longer flash a dead Shift gesture.** Holding Shift in Track View used to blink certain knob lights, implying a Shift+turn function — but those moved to jog-click long ago, so the flash promised something that did nothing. Removed. (Alt-params are still reachable via jog-click, shown by the down-arrow in the header.)
- **Automation now records after a count-in.** Arming Record from a stopped transport (which plays a 1-bar count-in first) and then turning an automation knob now captures the move. Previously the first knob turn right after the count-in was dropped on lanes that had no automation yet.
- **Drum tracks show the right pattern after switching with Shift + jog.** Switching to a drum track by holding Shift and turning the jog wheel now refreshes that track's lane steps, drum note names, and clip dots — matching Shift + bottom-row-pad. Previously they could show stale data if the track had changed while it wasn't selected.
- **Chromatic pad layout is remembered.** A track set to Chromatic (Shift + Step 8) now stays Chromatic after you suspend, exit, or reload the set — it was silently reverting to In-Key before.
- **Copying a drum lane carries its repeat cycle length.** Copy or cut a drum lane and its Note Repeat gate cycle length now comes along (and a cut source resets to the default 8) — previously the destination kept its own old cycle length against the copied gate pattern.
- **Drum pads play once in Move co-run.** While editing Move's drum sounds in co-run, tapping a drum pad now plays a single hit at the velocity you played — it was double-triggering and ignoring velocity before — and still selects that drum on Move for editing.

### Documentation
- **Manual: co-run gets its own chapter (§15).** Sound Sources & Co-Run Editing is now a dedicated chapter covering entry (Shift+Step 3 / Track Config), controls, exit (Step 3 blinks as the affordance), and Edit Synth/Slot specifics. Previously this was scattered across Track Config footnotes. "Forthcoming" labels removed — co-run works on Schwung 0.9.18+. "Patched Schwung" language updated to version-specific where known (Sch lanes → 0.9.17+).
- **Manual: Clock Follow and Clock Out documented (§16.6).** Clock Follow explains the Move-native integration in detail — the "dAVEBOx is the sequencer, Move provides clock/tempo/voices" model, practical setup steps, and the clear-Move-clips requirement. Clock Out is covered as its own subsection (dAVEBOx as clock master to external gear). Both require Schwung 0.9.16 or later for the audio-rate clock path.
- **New Quick Start guide + reorganized manual.** Added a separate `QUICKSTART.md` that walks new users from setup to a looping pattern with effects, scenes, and Performance Mode in six short lessons. The manual is reorganized into six clearly-signposted parts (Foundations · The Two Views · Building Patterns · Parameter Banks · Performance & Output · Reference) so each topic lives in one place — Conductor tracks now have their own chapter, and all the parameter banks are grouped together. Also corrected against the device: Track Config's Type is Keys/Drums/Cond (with a Layout entry), the Global Menu is listed in on-device order, and the obsolete "Save" menu action is replaced with the actual auto-save / Quit / Save-state behavior.
- **Manual corrections.** Fixed several spots where the manual didn't match the device: Performance-Mode capture length is set with the R0 pads (1/32–1/2 bar; there is no 1-bar or triplet capture), drum lane bank A/B switches with Up/Down (modes cycle with Shift+Step 8), the AUTO playhead step shows white, Shift+jog switches tracks in both views, and the step-edit K2 label reads "Note".

## [1.0b4] — 2026-06-07
### Features
- **Key/Scale changes transpose your clips.** Editing the global Key or Scale now moves all melodic clips with it, with a live preview as you turn the knob and a "Transpose clips?" confirm before it commits. Drum tracks are untouched.
- **Co-run surface polish.** Cleaner pad and step-button visuals in both co-run modes, with Step 3 as a consistent blinking exit and the routed slot/track highlighted on the side buttons.
- **Co-run auto-opens the instrument the track plays.** Entering Schwung co-run jumps straight to the chain slot that receives the track's channel — no more "which slot?" picker.
- **Per-lane automation loops.** Each automation lane can have its own loop length, playback speed, and step granularity, cycling independently from the clip. Set it up with Hold Loop on the AUTO bank.
- **Auto bank visual mode.** The AUTO bank now has a distinct look — a warm step-LED gradient, grayscale pads, and an OLED automation graph with a moving playhead.
- **Transport stop returns to resting values.** Stopping playback sends each automation lane's resting value so parameters don't get stuck.
- **Conductor tracks — real-time, non-destructive transposition.** A new track type (Track Config → Type → Cond) that transposes every playing melodic clip in real time from the note the Conductor plays — sequence a progression and all responding tracks follow it in key. Your written notes never change; the shift is live and reversible. One Conductor per session, with per-track responder, octave, and timing controls.
- **Scene bake can apply the Conductor.** Baking a scene with an active Conductor adds an "Apply Conductor?" step that can fold the live transposition permanently into each responding clip.
- **Ableton export can apply the Conductor.** Exporting with an active Conductor adds an "Apply Conductor?" step that folds the transposition into the exported clips, without touching your live session.

## [1.0b3] — 2026-05-30
### Features
- **Schwung chain knob automation (Sch lanes).** AUTO bank lanes can now target Schwung chain knob assignments (CC 102-109 absolute knob control). In ASSIGN mode, scroll left past AT to reach Sch1–Sch8 — each maps to a chain slot knob mapping. Recording, playback, resting values, step-edit, and delete all work identically to CC lanes. Routed via DSP `pfx_send` on the internal MIDI path — same-buffer delivery, no JS overhead. Requires Schwung 0.9.17.

### Fixes
- **Pads silent on Schwung v0.9.16.** The DSP inbound pad capability sentinel (merged upstream in v0.9.16) caused dAVEBOx to disable the JS live-note path, but the DSP on_midi path could fail to produce sound on stock Schwung. Fixed by moving the dispatch gate from JS to DSP — the JS path now always queues live notes as a fallback, and the DSP suppresses duplicates only when confirmed active.

## [1.0b2] — 2026-05-30
### Performance / UX
- **Lazy drum clip allocation.** Drum clips are now allocated per-track on drum mode entry instead of inline in every track. Default (1 drum track): ~7.5MB vs 60MB previously. No cap, no behavioral change.

### Fixes
- **Empty drum→melodic track conversion now reliably flips pad mode.** Previously, converting an empty drum track to melodic left DSP in drum mode (pads showed melodic layout but right half acted as velocity zones). Fixed by adding a get_param flush barrier for the empty-track path.
- **`delete_held` flag now shares padmap self-heal.** Moved from a separate `t0_delete_held` set_param (vulnerable to onMidiMessage coalescing) into the padmap payload's 35th token, giving it the same tick-based reconciliation as `pad_dispatch_muted`.
- **Incompatible state files prompt before erasing.** When loading a set saved by an older dAVEBOx version, a confirm dialog asks before wiping. "No" exits the module with the file preserved.

## [1.0b] — 2026-05-29
### Features
- **Per-clip / per-lane playback direction (Dir knob on CLIP and DRUM LANE banks).** Four modes: Forward, Backward, Pingpong-forward, Pingpong-backward. Mix directions across drum lanes freely. Bake and Ableton export honor direction — output is a forward-playing clip with notes rearranged to match directional playback.
- **Audio-reverse playback style (alt-mode on Dir knob).** Flip between Step (default) and Audio — in Audio mode, notes play "tape-reversed" during reverse motion. Pingpong + Audio gives fugue-machine-style one-forward + one-reversed cycle per note.
- **NOTE FX Len knob (K5) — non-destructive fixed length.** Per-clip (melodic) or per-lane (drum) fixed pre-gate length. Values: -- (passthrough), .25, .50, .75, 1, 2, 4, 8, 16 steps. Applied at playback, bake, and export.
- **Lgto (Legato) one-shot action on CLIP K8 / DRUM LANE K8.** Destructive rewrite: each note's gate extends to the next note's start. Undoable.
- **HARMONY bank: Hrm3 added, Unison removed.** Three harmony intervals (Hrm1/Hrm2/Hrm3) at ±24 semitones each. Scale-aware when Scale Aware is on.
- **Per-step trig conditions: Iter, Prob (was "Random"), and Ratchet.** Hold a step for the overlay. Iter gates steps on loop-cycle predicates (1/2 through 8/8). Prob rolls per-note at fire time (0–100%). Ratchet retriggers x2–x4 within one step. Applied across live playback, bake, and export.
- **Bank alt-params toggle with jog-click instead of Shift.** Sticky toggle with a flashing arrow icon. Works on CLIP, DELAY, AUTOMATION, DRUM LANE, REPEAT GROOVE, ALL LANES. AUTOMATION alt = ASSIGN mode.
- **CC automation latch overwrite recording.** Turn a knob to engage — continuously overwrites the lane along the playhead. Keeps writing even after you stop turning. Per-loop decimation keeps lanes clean.
- **Melodic pad pressure → aftertouch (Track Config → AftTch).** Off / Poly / Channel modes. Recorded into clips and plays back as interpolated automation.
- **AUTOMATION bank (renamed from CC PARAM).** Per-clip resting values with opt-in "—" floor, 1024-point cap, AT/CC type per knob, step LED gradient, knob-ring status colors, knob acceleration.
- **Clear Automation is undoable.** Undo also restores automation lost during clip clear/copy/cut/bake/row operations.
- **Save states (snapshots).** Up to 16 timestamped snapshots per set via Global Menu. Save, load (with confirm), and overwrite at cap.
- **Export to Ableton Live (.ablbundle).** Full 8-track × 16-scene export with baked clip notes, drum polymeter flatten, route-aware instruments, self-contained samples, multi-cycle bake for randomized/delayed clips, and progress display.
- **Track type conversion carries notes (Track Config → Mode).** Drums↔Keys translates sequenced notes. Empty tracks convert instantly.
- **Co-run improvements.** Edit Slot knobs drive chain params. Edit Synth reliable track landing + clean LED handoff. Co-run exit is Menu; Back navigates within the editor. Drum pad hold works for Move's per-drum editor. Side clip buttons lit solid white in Edit Synth.
- **Move-native knob spin stutters less in Edit Synth.** Shim coalesces CC detents per audio frame.
- **ARP IN bank reset (Delete+jog on ARP IN bank).** Resets all TARP params in one gesture.
- **Arp Steps overlay.** Jog-click on SEQ ARP or ARP IN for persistent step-interval editing (±24 scale degrees per step) + step-vel level editor. Loop+pad sets pattern loop length (1–8). Note/Session exits overlay. Pads suppressed during overlay.
- **Sub-bar launch quant preserves playhead phase.** 1/16, 1/8, 1/4, 1/2 phase-align into the new clip instead of resetting to step 0.
- **CLIP, DRUM LANE, and ALL LANES knob banks rearranged.** Consistent layout across banks. ALL LANES gains K1=Res (all 32 lanes) and K7=Dir (all lanes).
- **Melodic and drum NOTE FX banks rearranged.** Drum NOTE FX now hosts the per-lane MIDI-note editor (K1+K2).
- **Recording blocked in non-Forward direction.** Shows popup; bake first to freeze direction, then record.
- **Copy/cut carries Dir and RvSt to destination.**
- **Loop button blinks at ARP IN rate while track is latched.**
- **Delay Retrig knob (DELAY K7).** New note-on drains in-flight echoes (default ON). Clock Feedback moves to Shift+K1.
- **Shift+side row in Session View queues bar-quantized scene launch.**
- **Hold empty melodic step → auto-activates with lastPlayedNote and opens step edit.**
- **Tap Loop alone (drum track) unlatches all repeats on that track.**

### Fixes
- **Clear Session fully resets all state.** Global settings, mute/solo, snapshots, CC assigns, VelIn, JS state, TARP, channel, pad octave, route, looper all reset to factory defaults.
- **Global params persist on change.** Key, scale, BPM, metronome, etc. save immediately instead of only on suspend.
- **Pad drop self-heal.** Periodic readback detects and corrects stale pad_note_map entries within ~50ms.
- **No stuck notes when changing playback direction during playback.**
- **Fixed Move synth voice corruption after stopping legato playback.** No longer sends CC 123 for ROUTE_MOVE.
- **Bank param resets also reset Dir, RvSt, SqFl.**
- **Session view playing clips blink in sync with pad LEDs.**
- **Step length adjust: pressing end-of-span step now shrinks the note.**
- **OLED param display dismisses immediately on jog release.**
- **NOTE FX Len=.25 no longer plays at double length.**
- **First cycle after clip clear is no longer silent.**
- **Recording-suppressor flags cleared on every clip launch.**
- **REC arm no longer blocked by RvSt=Audio when Dir=Fwd.**
- **Dir display no longer flickers on bank jog onto CLIP.**
- **Capture+drum pad no longer cuts the playing note.**
- **PP/Bwd bake uses rounded step indexing matching live playback.**
- **SEQ ARP / ARP IN Retrig=On no longer stutters on rapid chord changes.**
- **Arp Steps Off removed; Skip renamed Step.**
- **Poly aftertouch works expressively under SEQ ARP and ARP IN.** DSP replays pressure onto every arp voice; fans AT across all sounding pitches.
- **Bank reset also resets SEQ ARP step params in JS mirror.**
- **HARMZ no longer drops notes during chords.** Output pitches are reference-counted per track.
- **Arp Steps overlay no longer fires on drum tracks.**
- **Drum step edit overlay uses 4-column layout matching melodic.**
- **SEQ ARP / ARP IN Arp Gate defaults to 100% (was 50%).**
- **Random mode selector moved to jog-click alt param (K8).**
- **All Lanes bank requires jog-click confirmation on entry.**
- **Step edit length knob refined with breakpoints and grid-snap.**
- **Zombie clips after clear are fixed.** Two independent bugs (stale state_full cache + set_param coalescing) resolved.
- **Pads no longer go silent after modifier toggle.** Self-heal reads back pad_dispatch_muted every 5 ticks.
- **Drum vel-zone pad release sends note-off.**
- **Lowest pad octave no longer ghost-lights three pads.**
- **Perf Mode loop pads no longer leave hanging notes.**
- **Clear Session no longer leaves track 1's pads stale.**
- **Clip/drum-lane copy and cut preserve loop_start.**
- **Selecting a clip with loop_start>0 lands on the correct page.**
- **Clip Clear preserves clip structure (only wipes notes).** Drum clear likewise.
- **Drum lane Reset also resets per-lane Rpt groove.**
- **Focused clip plays by default on transport start.** Also on track switch and after clip clear.
- **Press-Record during playback arms at next bar boundary (adaptive clips).**
- **Per-track active param bank persists across track switches and reload.**
- **Length and loop-window changes re-anchor playhead phase.**
- **Loop Double works on clips with loop_start>0.**
- **Drum lane Delete+pad does notes-only clear (preserves structure).**
- **Drum repeats fire through track mute when pad is held.**
- **Shift+pad no longer triggers Rpt1/Rpt2 latch on prior track.**
- **Record-arming during play no longer drifts TARP timing.**
- **Rpt1+Rpt2 rates persist across reload.**
- **Input Quantize is per-track and snaps to actual rate value.** Melodic tracks gain per-track InQ on CLIP K6.
- **Transport Stop unlatches TARP and Rpt1/Rpt2 across all tracks.**
- **TARP latch survives track/route/channel changes.**
- **Modal pad-interception fixed.** Pads no longer leak into synth during dialogs and modifiers on patched Schwung.
- **VelIn applies to live pad monitoring on patched Schwung.** TARP output also respects VelIn.
- **Velocity zone presses audible again on patched Schwung.**
- **Recording into clips with non-zero loop start lands inside the window.**
- **ARP IN first note after count-in records on step 0.**
- **Delete+Play clears every latch across all tracks regardless of transport state.**
- **Per-track octave shift persists per-set.**
- **Stuck live notes when touching Arp Steps knob mid-hold fixed.**
- **SEQ ARP Steps Mode takes effect on first turn.**
- **Clear Session resets drum tracks back to Keys (except track 1).**
- **Drum→Keys Mode flip actually takes effect on DSP.**
- **Mute silences TARP/Rpt1/Rpt2 emission while keeping latch alive.**
- **Co-run exit reclaims LEDs and clears modifiers.**
- **Bank reset / param reset actually reaches DSP.** All reset sites routed through deferred drain.
- **Coalescing remediation across copy/cut/clear/snapshot/scene/merge gestures.**
- **Various display fixes:** active drum lane shows empty correctly, triplet ARP rate labels visible, CC PARAM OLED values clear after automation clear, bank reset routing fixed for drum CC PARAM, note-duration step LEDs match played length, track overview header drops Tr# indicator, AUTOMATION bank auto-dismisses, Shift hint overlay drops on compound modifier, drum-lane step copy flashes source.
- **Hot-path debug probes gated behind compile flag.** Prevents RT thread throttle from forced file writes.
- **Volume knob (CC 79) no longer stutters playback.** Dropped at top of MIDI handler.
- **Shift+Step3 co-run shortcut is Track View only.**
- **Side clip button focuses clip on press, not at legato boundary.**
- **Save/Quit/Shift+Back no longer drops DSP save under coalescing.**
- **Drum lane Cut gesture (Copy+Shift+lane+lane) now works.**
- **Hanging notes during fast or polyphonic live play fixed.** Same-tick off+on pairs drain in arrival order.
- **No more stuck notes when changing octave while holding a note.**

### Performance / UX
- **Pad input rewired to audio thread on patched Schwung.** Better chord cohesion and lower input latency.
- **ROUTE_EXTERNAL latency jitter ~7.6× tighter on patched Schwung.** Stddev 10.25ms → 1.35ms.
- **Count-in capture window tightened to last 1/8 note.**
- **ARP IN plays through count-in.** ARP IN with Sync=Off captures during count-in pre-roll.
- **Drum repeats during count-in + Repeat Sync toggle + true sub-step recording.**
- **Co-run drum pads invert into track colors.** Selected lane = track color, others = white.
- **Shift+bottom-row pads: active track is solid bright, others blink dim.**
- **New splash art pool.** 7 new frames added, 2 dropped.
- **Nudge knob folded onto Shift+K2 (Shft).**
- **Loop and Capture buttons have visible dim grey ambient.**
- **Shift+jog in Session View steps the active track.**
- **Various knob speed improvements:** NoteFX Gate 4×, Quantize 2×, melodic step-edit pitch, CC bank acceleration.
- **Step-entry velocity rule unified** across drum and melodic tracks.
- **Track-bank OLED returns to overview faster (~1s instead of ~4s).**
- **Recording CC automation no longer fights the knob.**
- **Drum repeats respond to pad pressure.**
- **Held CC step shows recorded value, not live knob value.**
- **Drum Shift+Delete+Jog popup reads "LANE PARAMS RESET".**
- **Alt-mode label "RvSt" renamed to "Rvrs".**
- **Perf View knob LEDs show looper state.** Touch toggles looper.
- **Sample tap in Session View is no-op (was incorrectly opening bake dialog).**

### Documentation
- **Full revision and reorganization of MANUAL.md.** Six parts, consolidated chapters, standardized terminology, verified all claims against source.

## [0.4.0] — 2026-05-15
### Fixes
- **Input Quantize / Step Grid Misalignment:** Drum recording now uses midpoint-rounding step windows; Input Quantize correctly rounds to the nearest step boundary across all live recording paths.

## [0.3.7] — 2026-05-14
### Fixes
- **Chord-press monitoring now plays every note.** Simultaneous pad presses no longer drop notes due to set_param coalescing. Live notes batch into a single payload per tick.
- **Drum chord recording lands in one DSP buffer.** Batched into single payload per tick instead of one entry per tick.
- **Drum recording inline-monitors via DSP.** Eliminates duplicate set_param collision on armed-track chord recordings.

## [0.3.6] — 2026-05-14
### Documentation
- **MANUAL.md crash disclaimers softened for Schwung v0.9.13.** External MIDI routing no longer crashes on current Schwung.

### Fixes
- **Drum clip switches keep polyrhythmic lanes in phase.** All launch sites anchor each lane's playhead to its expected position based on elapsed time.

### Features
- **Loop window set via Loop+step range gesture.** Hold Loop + hold a page step + tap another to set loop window. Non-destructive — notes outside window preserved.

### Performance / UX
- **ARP IN latch visual feedback.** Latched pad LEDs stay lit white; Arp chip inverts on OLED.
- **Loop clears latched ARP IN notes without dropping Ltch.**
- **Re-press a latched note to drop it (accumulate mode).**

## [0.3.5] — 2026-05-13
### Features
- **Shift+Step 3 — Edit Synth / Edit Slot shortcut.** One-press co-run entry for the active track's route type.
- **Swing applies to ARP IN, SEQ ARP, and drum repeats with transport stopped.** Live one-shot taps always bypass swing.

### Performance / UX
- **Note/Session button LED blinks during co-run** to advertise exit gesture.

### Fixes
- **Drum step + pad LEDs refresh when switching clips from Session View while stopped.**
- **Drum Rpt1/Rpt2 recording captures sub-step fires.** Multiple hits per step with InQ Off now recorded.
- **Hanging notes during ARP IN chord-changing with swing resolved.** Echoes and deferred offs get per-event swing scheduling.

## [0.3.0] — 2026-05-12
### Features
- **Euclidean rhythm knob (DRUM LANE K4).** Per-lane Bjorklund hit-count placer that diffs against existing hits.
- **Capture + scene-row button** snapshots current performance into a scene row.
- **Edit Slot... co-run** — hands OLED + jog to Schwung's chain editor (capability-gated to patched Schwung).
- **Edit Synth... co-run** — hands OLED + jog to Move's native device editor (capability-gated to patched Schwung).

### Performance / UX
- **Perf View knob LEDs show looper state; touch toggles looper.**
- **Unified step-entry velocity rule** across drum and melodic tracks.
- **Nudge knob folded onto Shift+K2.** Frees a knob slot on CLIP/DRUM LANE/ALL LANES.
- **Loop and Capture buttons have visible ambient lighting.**
- **Shift+jog in Session View steps active track.**
- **Various knob speed improvements** (Gate 4×, Quantize 2×, step-edit pitch).

### Fixes
- **Shift hint overlay drops on compound modifier press.**
- **Drum-lane step copy flashes source step.**
- **Hanging notes during fast polyphonic live play fixed.**
- **Step-entry velocity consistency** — tapping a step writes fixed vel 100 instead of inheriting stale pad velocity.
- **Shift+Step menu shortcuts target by label** instead of hardcoded indices.
- **MIDI DLY Lvl defaults to 127 on all drum lanes** (was 0 on tracks 1–7).
- **Panic sweeps all 16 MIDI channels on every active route.**

### Persistence
- UI sidecar v=4→v=6: adds per-track Euclidean counts, drumVelZoneArmed, and Schwung-slot assignment.

## [0.2.0] — 2026-05-11
### Features
- Loop+Play restarts playback from the visible page
- Perf Mode preset mods are individually toggleable; Latch is purely a mode switch
- Perf Mode OLED redesigned with active mod list and footer chips
- Top-row Perf pad LEDs are static (no flashing)

### Fixes
- Removed rec-arm count-in OLED takeover
- Melodic live-recording note-off step-array mirror uses correct rounding

### Performance / UX
- Action popup duration halved (~520ms)
- Step hold-to-save duration shortened (~750ms)

### Documentation
- MANUAL.md rewritten as comprehensive user guide
- Performance Mode appendix updated

## [0.1.0] — 2026-05-11

Initial public release.

### Features
- 8 tracks (melodic + drum), 16 clips per track, up to 256 steps per clip
- Per-clip effects chain: TARP, NOTE FX, HARMZ, MIDI DLY, SEQ ARP
- Bake — render the effects chain back into note data (multi-loop, wrap mode)
- Live recording with count-in pre-roll
- 32-lane drum tracks with per-lane loop length, effects, and note repeat
- Scale-aware everything: pitch random, harmonizer, delay, manual transposition
- Performance Mode: 24 mods × 16 snapshot slots, hold/lock/latch interaction
- 8 CC automation lanes per track, per-clip at 1/32 resolution
- Mute/solo with 16 snapshot slots
- Copy/paste for notes, steps, clips, and scenes
- Per-track MIDI channel and routing (Move · Schwung · External)
- Suspend/resume — background playback while browsing Move's native UI
- Set state inheritance — duplicate a Move set, inherit dAVEBOx state by name

### Known limitations
- External MIDI input into Move-routed tracks crashes Move
- Suspending while a Move-routed drum track is playing can crash Move
- Volume knob briefly interrupts MIDI output
- Powering Move off from within dAVEBOx causes a brief hang
