# Known bugs

Open issues found during playtesting, to resolve later. Remove an entry once
its fix is verified in-game.

## Open

### Viktor's cyberware menu starts in tutorial mode on first open

- **Found:** 2026-11-24, clean-slate *Start Ascendancy* run (`2f55cff`).
- **Repro:** New clean-slate run → go to Viktor's clinic → open his ripperdoc
  (cyberware) menu for the first time.
- **Observed:** The menu runs the vanilla ripperdoc tutorial flow, so only the
  3 tutorial cyberware slots are available.
- **Workaround:** Follow the tutorial arrows and confirm; the full menu is then
  available.
- **Expected:** The full ripperdoc menu opens directly, with no tutorial.
- **Root cause (verified in `refs/cyberpunk`):** `RipperDocGameController.OnInitialize`
  (`UI/fullscreen/ripperdoc/ripperdoc.swift:476-477`) sets `m_vikTutorial` when
  the vendor is `Vendors.wat_lch_ripperdoc_01` and `q001_ripperdoc_done == 0`.
  `vendorHubMenuGameController.swift:198,422` uses the same fact to hide the
  Trade/Character/Crafting tabs. `q001_ripperdoc.questphase` normally sets
  `q001_ripperdoc_done = 1` after Vik installs Kiroshi/PowerGrip, which a
  clean-slate run never reaches. The 3 tutorial slots are gated separately by
  `tutorial_ripperdoc_{eyes,hands,armor}_passed` and
  `tutorial_ripperdoc_items_added`.
- **Fix applied:** `SanitizerSystem.ApplyCleanSlateFacts` now sets
  `q001_ripperdoc_done = 1`, the three tutorial-passed facts,
  `tutorial_ripperdoc_items_added = 1` and `ep1_ripperdoc_tutorial_seen = 1` on
  every clean-slate bootstrap. This is idempotent and also runs on load, so new
  runs and existing clean-slate saves both pick it up. None of these facts
  completes `q001` (`q001_done` stays 0), so the story-free clean-slate rules
  hold.
- **Status:** Fix applied; **pending in-game verification**. Static checks pass.
  To verify, open Viktor's ripperdoc menu on a fresh *Start Ascendancy* run and
  on an existing clean-slate save: expect the full cyberware catalogue and the
  Trade/Character/Crafting tabs, with no tutorial arrows and no tutorial
  Kiroshi/PowerGrip/armor stock.
