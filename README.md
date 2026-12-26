# "Sections" fork

This fork contains a couple changes and additions to the editor in its `sections` branch for quality of life improvement, as well as adding useful functionality for charting 4+ panel stamina and (to a certain extent) tech. These changes include:

- Support collapsible sections in dialogs
  - Adds support for collapsible dialog sections, as well as saving the state of those collapsed sections on program / dialog close.
  - Implemented on "SIMFILE PROPERTIES" and "CHART PROPERTIES" dialog boxes.
- Support editing / loading new `.ssc` fields
  - Adds support for editing and loading the `#CHARTNAME`, `#DESCRIPTION`, and `#CREDIT` per-chart fields when saving and loading `.ssc` files. 
  - NOTE: Previous versions of ArrowVortex saved `.ssc` files using `#DESCRIPTION` as the de-facto "Step artist" field. The current paradigm has `#CREDIT` as the Step artist field, `#DESCRIPTION` as the technique / breakdown field, and `#CHARTNAME` as a naming field for each chart difficulty. Therefore, `.ssc` files created before this change will have their Step artist be located in the `#DESCRIPTION` field until they are updated.
- "Candle" & "Facing direction" tracking.
  - Uses the parity solving algorithm implemented in SMEditor to track and display "candles" (a colloquial term used to describe a certain step pattern, ie. `LDLU ...`)
  - Displays different colored candle labels on the notefield. The last seen candle sticks to the top of the screen so the user always knows what foot the last candle was placed on.
    - TODO: fix candle label stickiness being wrong when Reverse Scroll is enabled. (Sticks to the top of the screen still)
  - Candle labels can be clicked on and jump the user to the row they are on.
  - Track and display the current direction a player would be facing during a prospective pattern (Also tracks & displays the "monodirectional" percentage).
  - Adds candle density tracking to the NPS graph (as well as a "Seperate L/R" option to see each individually).
- "Sections" dialog; A more advanced copy-pasting and song sectioning system.
  - Implements a new Sections dialog menu which allows the user to define, copy, paste, and manage repeating musical sections ***automatically***:
    - Highlighting a region and clicking "Create Base" defines the selected region as the main/base member of a section group.
    - Clicking "Place Copy" while having the desired group/section highlighted will place a preview of an exact copy of that group down on the cursor's position.
    - The user can change properties of this section before fully placing it down to prevent overwriting already written sections.
    - **Properties**
      - Name (default Section `n`)
      - Horizontal / Vertical mirror (toggle)
      - Note shifting by any quantization.
      - Crop section start / end
      - Has alternate* (Explained below.)
    - Copies of a section base can have any of the above properties. Notes within the section base are automatically updated on all of its child copies, and then the copy's modifiers are applied.
    - A song's structure is usually consistent, but also evolves and progresses. When a section's copies are edited, the changes will stay local to that copy. Modifiers are applied afterward, so future tweaks to the mirror and quantization shifting will keep the edited notes in the expected place.
    - Hold shift and hover over a section's top-right corner to delete it.
      - This does not delete the notes within the section. It just deletes the section itself.
    - If a section has local edits, those edits can be reverted by clicking the refresh icon that replaces the (*) icon.
      - If a region or specific notes are highlighted, you can choose to revert just those notes in the dialog box.

These features were implemented with 4+ panel stamina charting in mind. Several of the features (such as tracking / visualizing candles, mono, etc.) are somewhat optimized for this purpose, but can be used in other forms of 4+ panel charting too.

# ArrowVortex

ArrowVortex is a simfile editor for Windows. It can be used to create or edit stepfiles for various rhythm games, such as StepMania, ITG, osu!, and other games which support DDR-style and/or PIU-style panel layouts.

This is a continuation of the original project by Bram 'Fietsemaker' van de Wetering. He has graciously allowed for the open sourcing of this code so that development can continue.

See the [About this project](#about-this-project) section below for more information about this repository.

## Features

Some of the features that ArrowVortex has to offer include:

- Automatic BPM/offset detection
- Automatic stream generation
- Automatic difficulty estimation
- Full editing history with undo/redo
- Dancing Bot: plays your charts using two virtual feet
- Powerful editing tools: copy/paste/mirror/expand/compress/etc.
- Scrollable minimap with chart preview, for easy navigation
- Supports Ogg Vorbis conversion for MP3/WAV files
   - requires any version of `oggenc2.exe`, available from [RareWares](https://www.rarewares.org/ogg-oggenc.php)
- Fully customizable shortcuts
- Customizable game styles and noteskins

The following features are exclusive to the newer versions of ArrowVortex provided here:

- Support for Fake and Lift note types
  - New "Convert" menu options for converting to Fakes or Lifts
- Timestamps can be copied and pasted
- Complete support for custom snaps (copy-pasting, saving, editing)
- Non-destructive paste option (Shift+Ctrl+V)
- New visual sync feature, inspired by DDreamStudio (sub-beat placement)
- Wider range and finer granularity in zooming
- Fixed Mini options have been replaced with a slider
- Ability to show Stepmania-style preview during playback
- Auto-jump to next snap option

## Supported formats

Audio formats:
- Ogg Vorbis (.ogg)
- MPEG-1 Audio Layer III (.mp3)
- Waveform Audio File Format (.wav)

Simfile formats:

- StepMania/ITG (.sm)
- StepMania 5 (.ssc)
- Dance With Intensity (.dwi)
- osu! (.osu)

Game styles:

- Dance Single
- Dance Double
- Dance Couple
- Dance Routine
- Dance Solo
- Pump Single
- Pump Halfdouble
- Pump Double
- Pump Couple

# About this project

## Support and Contributing to the project

When you have questions about ArrowVortex and its functionality, make a discussion topic!

If you would like to report bugs or suggest simple features to add, please use the issue templates to do so. Make sure an issue for your problem doesn't exist before you create a new one.
When the changes you would like to add are of a larger scope (e.g. adding a new subsystem to the editor or redesigning a popup window), make a discussion instead.

Pull requests to add features and fix bugs are always welcomed. Please reach out to @uvcat7 with any questions. After a contribution, @uvcat7 will add you to the repository as a collaborator.

## Support and Contributing to the project

When you have questions about ArrowVortex and its functionality, make a discussion topic!

If you would like to report bugs or suggest simple features to add, please use the issue templates to do so. Make sure an issue for your problem doesn't exist before you create a new one.
When the changes you would like to add are of a larger scope (e.g. adding a new subsystem to the editor or redesigning a popup window), make a discussion instead.

Pull requests to add features and fix bugs are always welcomed. Please reach out to @uvcat7 with any questions. After a contribution, @uvcat7 will add you to the repository as a collaborator.

## Support and Contributing to the project

When you have questions about ArrowVortex and its functionality, make a discussion topic!

If you would like to report bugs or suggest simple features to add, please use the issue templates to do so. Make sure an issue for your problem doesn't exist before you create a new one.
When the changes you would like to add are of a larger scope (e.g. adding a new subsystem to the editor or redesigning a popup window), make a discussion instead.

Pull requests to add features and fix bugs are always welcomed. Please reach out to @uvcat7 with any questions. After a contribution, @uvcat7 will add you to the repository as a collaborator.

## Building ArrowVortex

The project uses CMake for building and vcpkg for package management. Currently Visual Studio is recommended for building the solution, since the project is Windows-only. The Visual Studio Build Tools are required.

See the [build details](BUILDING.md) for more information.

## License

ArrowVortex is provided under the GPLv3 license, or at your option, any later version.

The original author provided the volunteer developers with an archive of the source code, which did not include a formal license. The original author explicitly requested that any new code developed by the volunteer developers be released under a license which prevents the code from being used in closed source software. The volunteer developers, as a separate party, have acted in good faith to comply with this request and bear no liability for the licensing status of the original code as provided to them.

For licensing info on the dependent projects and a list of contributors, see the [CREDITS file](CREDITS).
