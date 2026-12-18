<p align="center">
  <img src="app/resources/icons/logo-source.png" alt="Rowan logo" width="128">
</p>

<h1 align="center">Rowan</h1>

<p align="center">
  <strong>A fast, quiet PostgreSQL client for Windows.</strong><br>
  Opens in under a second, never freezes on a slow query, and shows you exactly what will change before you commit.
</p>

<p align="center">
  Windows 10 &amp; 11 &nbsp;·&nbsp; PostgreSQL &nbsp;·&nbsp; Version 0.1.0, the first public release
</p>

<p align="center">
  <img src="docs/images/main.png" alt="Rowan's workspace browsing a 5-million-row orders table, with the sidebar, row detail and console">
</p>

> Download Rowan from the [GitHub releases page](https://github.com/jeffreyfrederick/rowan/releases). It supports PostgreSQL only; a macOS version from the same codebase is planned.

## Contents

- [Features](#features)
- [Design principles](#design-principles)
- [Building from source](#building-from-source)
- [Running the tests](#running-the-tests)
- [Project layout](#project-layout)
- [Reporting bugs](#reporting-bugs)
- [License](#license)

## Features

| Area | What you get |
|---|---|
| **Connections** | Saved connections with groups, tags and status colors; SSL with every libpq mode and certificate files; SSH tunnels with host-key verification; passwords in Windows Credential Manager; import from a `postgresql://` URL; export and import of connection files |
| **Workspace** | Tabs, split panes and multiple windows; one workspace per database with a database stack; a left sidebar for items, saved queries and history; a right sidebar for row detail; a console that logs every statement Rowan sends |
| **Data grid** | Smooth paging through tables with millions of rows; multi-column sort; a full filter bar, quick filters and a column filter; pinned columns; foreign-key navigation; Quick Look for JSON, XML, long text and binary values; copy as CSV, JSON, Markdown or SQL |
| **Editing** | Inline cell edits, row inserts, duplicates and deletes, all staged in a change set and committed together in one transaction with parameterized statements; undo and redo; a preview of the exact SQL before it runs |
| **Structure** | Edit columns, keys, indexes, triggers, views, materialized views, functions and schemas; every change is staged and committed like data edits |
| **SQL editor** | Context-aware autocomplete (tables, columns, aliases, CTEs, foreign-key joins, snippets); run the current statement or the whole script; streaming results with Load more; multiple result tabs; query parameters; beautify and uglify; multiple carets; find and replace; Vim key bindings; saved queries in folders and `.sql` files |
| **Safety** | Safe Mode levels per connection; read-only connections; confirmation for UPDATE and DELETE without WHERE; a default statement timeout; an optional passcode lock |
| **Tools** | Process list, user management, search across a database, ER diagram, backup and restore through bundled `pg_dump` and `pg_restore`, CSV, JSON and SQL dump import, export to CSV, JSON, SQL and Excel, background jobs, and a Metrics Board |
| **Look and feel** | A single unified title bar, light and dark themes that follow Windows, accent colors, two densities, a translucent Mica sidebar on Windows 11, and a full keyboard-first keymap that can be rebound |

## Design principles

- **The UI thread never waits on the network or the database.** Every connection has its own worker thread that owns the libpq connection; jobs go down and row batches come back as queued signals.
- **Nothing is written until you commit.** Data and structure edits go into a change set. Commit runs them inside one transaction as parameterized statements and rolls back on any error.
- **Tables without a primary key are read-only.** Rowan never guesses a row's identity.
- **One set of design tokens.** Colors, sizes, spacing, radii and fonts come from a single `Theme`, which generates the style sheet and palette for both themes.

## Building from source

### Requirements

| Tool | Version | Notes |
|---|---|---|
| Visual Studio | 2022, with the "Desktop development with C++" workload | Provides MSVC, Ninja and vcpkg |
| CMake | 3.21 or later | |
| Qt | 6.11.1, `msvc2022_64` | Modules: Core, Gui, Widgets, Concurrent, Network, Svg, Pdf, PdfWidgets. Linked dynamically under the LGPLv3 |
| vcpkg | Manifest mode | Installs libpq, OpenSSL, libssh2, SQLite, RapidJSON and zlib from `vcpkg.json` |

`tools\run.ps1` finds Visual Studio, vcpkg and Ninja on its own. Set `QT_ROOT` if Qt isn't installed at `C:\Qt\6.11.1\msvc2022_64`, and `VCPKG_ROOT` to use a vcpkg other than the one bundled with Visual Studio.

### Build and run

```powershell
# Debug build, then launch Rowan
.\tools\run.ps1

# Build without launching; pick a configuration and target
.\tools\run.ps1 -NoLaunch -Config Release -Target all
```

Output goes to `out\build\x64-debug` or `out\build\x64-release`. The first build takes a while because vcpkg builds the dependencies.

Backup and restore look for `pg_dump` and `pg_restore` next to the app. In a development build, point `ROWAN_PG_TOOLS` at a PostgreSQL `bin` folder instead.

## Running the tests

There are three test programs:

| Program | Covers |
|---|---|
| `core_tests` | SQL handling, the change set, the formatter, autocomplete, storage, import and export, the driver, and SSH tunnels |
| `uikit_tests` | Theme tokens, restyled controls, sheets, and the frameless window |
| `grid_tests` | The app's windows and views, driven through Qt's shortcut map |

The live sections need a private PostgreSQL server, and the SSH sections need a private SSH server. Both listen on `127.0.0.1` only:

```powershell
.\tools\dev-postgres.ps1 start   # PostgreSQL 17 on port 55432, with the test data loaded
.\tools\dev-ssh.ps1 start        # OpenSSH on port 2222, keys only
.\tools\dev-ssh.ps1 start -Name fail -Port 2223   # a second one the failure tests stop, kill and re-key
```

Then run the programs offscreen:

```powershell
$env:QT_QPA_PLATFORM = 'offscreen'
$env:ROWAN_TEST_PG_PORT = '55432'
$env:ROWAN_TEST_SSH_PORT = '2222'
$env:ROWAN_SSH_DIR = "$env:LOCALAPPDATA\Rowan-dev\ssh\client"
.\out\build\x64-debug\core_tests.exe
.\out\build\x64-debug\uikit_tests.exe
.\out\build\x64-debug\grid_tests.exe
```

| Variable | Effect |
|---|---|
| `ROWAN_TEST_PG_PORT` | Runs the live database tests against that port |
| `ROWAN_TEST_SSH_PORT`, `ROWAN_SSH_DIR` | Run the SSH tunnel tests |
| `ROWAN_TEST_SSH_FAIL_PORT` | Runs the SSH failure tests against the `-Name fail` server: refused, timed out, turned down, re-keyed, killed idle and mid-query. `ROWAN_TEST_ONLY=testLiveSshFail` runs just those in `core_tests` |
| `ROWAN_TEST_ONLY=testA,testB` | Runs only the named `grid_tests` |
| `ROWAN_TEST_VERBOSE=1` | Prints every passing check |
| `ROWAN_TEST_SHOTS=<folder>` | Saves screenshots of every sheet in both themes |
| `ROWAN_TEST_NATIVE=1` | Also runs `uikit_tests`' window frame checks on real (see-through) windows, which can take the keyboard focus |

A full `grid_tests` run against the live server takes about ten minutes. Each build folder keeps its own test settings, so runs from two checkouts don't interfere. Two copies of the same build shouldn't run at once.

`rowan-demo.exe` opens any screen with sample data and can save a screenshot (`--grab file.png`); see `tests/demo_main.cpp` for its options.

## Project layout

| Folder | Contents |
|---|---|
| `ui-kit/` | The shared UI shell: frameless window, title bar, window controls, sidebar, toolbar, sheets, `Theme` and restyled controls |
| `app/` | Rowan's windows and views: welcome window, workspace, data, structure and query views, tools and settings |
| `core/` | Session controller, change set, SQL script handling, autocomplete, formatter, storage, SSH tunnel, and the import, export and backup tools |
| `drivers/postgres/` | `PgDriver`, the libpq implementation of `IDriver` |
| `tests/` | The three test programs, the demo, the fake driver and the seed data |
| `tools/` | Build script and the private PostgreSQL and SSH servers for development |
| `docs/` | Screenshots and the user guide |

## Reporting bugs

Found a bug or have an idea? Open an issue on the [Issues page](https://github.com/jeffreyfrederick/rowan/issues).

## License

Copyright © 2026 Jeffrey Scott Frederick.

Licensed under either of [Apache License, Version 2.0](LICENSE-APACHE) or [MIT license](LICENSE-MIT), at your option.

Unless you explicitly state otherwise, any contribution intentionally submitted for inclusion in this work by you, as defined in the Apache-2.0 license, shall be dual licensed as above, without any additional terms or conditions.

Third-party components keep their own licenses: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Qt is used under the LGPLv3, linked dynamically. The bundled fonts (Inter and JetBrains Mono) are under the SIL Open Font License 1.1. The Mozilla CA bundle is MPL-2.0, which is file-level copyleft and compatible with this license choice.
