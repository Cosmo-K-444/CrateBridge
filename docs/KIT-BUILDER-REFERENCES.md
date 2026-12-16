# Kit-builder references

Consolidated-build feature: build a drum kit program from samples browsed and
previewed on a network drive, without leaving the MPC.

This is research notes only. Gemini must verify each repository,
licence, and current status before copying any code or assets.

## Planned kit-builder behaviour

1. Select samples while browsing or previewing.
2. Assign samples to pads.
3. Set mute or choke groups.
4. Audition pads before saving.
5. Save a drum kit `.xpm` program.
6. Copy samples into the program data folder, planned as
   `_[ProgramData]` beside the program, exact layout to verify.
7. Expansion export only if it fits without weakening kit proof.

Rules:

- Kit building is in the same consolidated build as SMB browse,
  preview, inspection, and import. Scope inventory only; Kramer decides implementation order.
- Exact `.xpm` layout must be verified with fixture files and hardware.
- Referenced sample paths must survive copying to local storage.
- Missing or unsupported samples are reported, not hidden.

## References

| Project | Target | Licence noted | Reuse stance |
| --- | --- | --- | --- |
| Expansion Lab by Guizmoh | Desktop computer app | MIT | Candidate reference for `.xpm`, `Expansion.xml`, 128 pads, audio conversion to WAV |
| Wavethings MPC Kit Creator | Desktop/source tool | MIT source noted | Candidate reference for random `.xpm` kits from folders and choke groups |
| Lucky Dip by sd88me | On-MPC plugin, Gen2 tested on Live III, OS 3.10 noted | Verify before reuse | Strong pattern reference: random 16-pad kit, export `.xpm`, copy or link samples |
| PotentialBreaks | MPC plugin, Gen1 tested, Gen2 untested noted | MIT noted | Candidate reference: SAVE KIT `.xpm`, WAVs in `_[ProgramData]`, plus `.mid` |
| keebz MPC Kit Builder | Mac GUI | MIT noted | Candidate reference for `.PGM`/`.SND`, `.xpm`, `.mpcsample` handling |
| WorldLinkStudio/mpcsample, MPC Sample Kit Maker | MPC Sample | GPL-3.0 noted | Reference for `.xpj` Sample kits; target differs from G2 standalone |
| tarikcampos MPC-Sample-Toolkit, MPCTK | MPC Sample, Python | Open source noted, verify exact licence | Reference for `.xpj` reader/writer, template approach, hardware validation notes |
| BeatOS-TheMakerLicious | Verify target | Licence unclear / NOASSERTION noted | Reference only. Do not reuse code |
| ConvertWithMoss | Desktop converter | Verify exact licence before reuse | Reference for MPC keygroup/drum `.xpm` and project/track `.xpj`/`.xty` handling |

## What to learn from each class

Desktop kit builders:

- Program file structure.
- Expansion layout.
- Audio conversion choices.
- Pad, layer, and choke-group fields.

On-MPC kit builders:

- Touch workflow.
- Pad audition.
- Export path choices.
- Copy versus link sample behaviour.

MPC Sample tools:

- Project structure ideas only.
- Sample target differs from G2 standalone.
- Do not assume file compatibility.

## Licence rule

- This project is GPL-3.0.
- MIT and GPL-3.0 references still need exact verification.
- Unclear licence means reference only, no copied code.
- Record repository, licence file, version, and date checked in the
  task report before any reuse.
