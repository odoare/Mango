# Changelog

All notable changes to Mango. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/).

To release: rename `[Unreleased]` to `[X.Y.Z] - YYYY-MM-DD`, start a new empty
`[Unreleased]` above it, commit, then tag `vX.Y.Z`. The version comes from the
tag alone (`cmake/Version.cmake`). The release workflow publishes that section
as the release notes, and stops before building if the tag has no section
here (`.github/changelog-notes.sh`).

## [Unreleased]

### Added

- **Player**, a twelfth lane effect: it plays your own sounds. Each block draws
  a sound and one of its markers, then retriggers that slice at a drawn rate,
  with pitch, speed, an envelope and a Std knob for each. New block keys: `snd`,
  `mark`, `pitch`, `speed`.
- **Samples pane**, over the lanes: up to eight sounds of 30 seconds, with
  markers found at their onsets and edited by hand. The sounds are saved in
  sessions and presets.
- **Player stops with the DAW**, in the settings behind the gear: Player lanes
  are silent while the DAW is stopped. Off by default, for every instance.
- **Random lanes.** The dice in a lane's header draws blocks, override texts and
  knob positions for that lane, each with its switch, and undoes the last draws.
- Click the background of a lane's header to show its knobs, without selecting a
  block. The header of the lane shown is lit.

### Changed

- If a project **automates a lane's effect type**, check that automation: hosts
  store it as a fraction of the list, which now has twelve entries. Saved
  sessions and presets are not affected.

### Fixed

- Loading a preset or a session saved before a parameter existed now sets that
  parameter to its default. It used to stay where it was, so the same preset
  could sound different: the Std knobs of 0.2.0 did this with every factory
  preset.

## [0.2.3] - 2026-12-19

### Added

- **GUI size.** A gear in the top bar opens the settings: the size of the
  window and everything in it, 50 to 200 % in steps of 10. Saved for every
  instance; open windows follow at once.
- **Makefile** (Linux). `make` builds the plugins in Release; `make install`
  also copies them in: VST3 to `~/.vst3`, CLAP to `~/.clap`, the standalone
  app to `~/bin`. `make uninstall` removes them.

## [0.2.2] - 2026-12-11

### Fixed

- The Linux build (the plugin and the standalone) is made on Ubuntu 24.04
  again: built on GitHub's newest Ubuntu, it asked for glibc 2.43 and did
  not load on older systems. It now runs with glibc 2.39 or later
  (Ubuntu 24.04, Debian 13 and later).

## [0.2.1] - 2026-11-29

### Added

- **CLAP** format, beside VST3, AU and the standalone application (CLAP id
  `com.fx-mechanics.Mango`), in every release archive and in the macOS
  installer.
- **FxmeNet support.** Under [FxmeNet](https://github.com/odoare/FxmeNet),
  Mango plays on the server while its editor stays in the DAW and works as
  usual: playheads, active blocks, meters, tempo and held MIDI notes show
  what the server plays, every edit (blocks, lane order, config bank,
  presets) reaches the server, and a quantised config recall lands on the
  server's bar or pattern.
- The window shows the exact build: `0.2.1` on a release, `0.2.1-3-gabc1234`
  for a build made three commits after it.

### Changed

- The splash shows for one second the first time the editor opens in a run
  (two seconds when opened from the top bar), with a link to
  fx-mechanics.com under it.
- Built with JUCE 9 (was JUCE 8).
- The block override language (`key=value` per sequencer block) now lives in
  FxmeTools, shared with Otomatotamoto's Mango agents. It reads and behaves
  exactly as before.
- Building from source: FxmeTools is no longer a git submodule. A plain
  `git clone` then `cmake -B build` fetches JUCE, FxmeTools and
  clap-juce-extensions at the commits pinned in `cmake/Dependencies.cmake`;
  sibling clones next to the repository are used instead when present
  (`-DFXME_USE_SIBLINGS=OFF` turns that off).
- The version comes from the git tag only (`cmake/Version.cmake`): there is no
  number to keep in step in `CMakeLists.txt` or the release workflow any more,
  and the release workflow checks that what it built matches the tag.
- macOS builds run on GitHub's `macos-15` runners (`macos-14` is no longer
  offered); still universal, still for macOS 10.13 and later.
- README: the macOS installation steps cover macOS 15 (Sequoia), where an
  unsigned installer is allowed from System Settings → Privacy & Security
  (*Open Anyway*), right-click → Open no longer being offered.

### Fixed

- A long version (a development build's `0.2.1-3-gabc1234`) is no longer cut
  in the top bar.

## [0.2.0] - 2026-08-22

## [0.1.3] - 2026-08-04

## [0.1.2] - 2026-08-02

## [0.1.1] - 2026-08-02

## [0.1.0] - 2026-07-25

Releases up to 0.2.0 predate this file: their notes are on the
[releases page](https://github.com/odoare/Mango/releases).

[Unreleased]: https://github.com/odoare/Mango/compare/v0.2.3...HEAD
[0.2.3]: https://github.com/odoare/Mango/compare/v0.2.2...v0.2.3
[0.2.2]: https://github.com/odoare/Mango/compare/v0.2.1...v0.2.2
[0.2.1]: https://github.com/odoare/Mango/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/odoare/Mango/compare/v0.1.3...v0.2.0
[0.1.3]: https://github.com/odoare/Mango/compare/v0.1.2...v0.1.3
[0.1.2]: https://github.com/odoare/Mango/compare/v0.1.1...v0.1.2
[0.1.1]: https://github.com/odoare/Mango/compare/v0.1.0...v0.1.1
[0.1.0]: https://github.com/odoare/Mango/releases/tag/v0.1.0
