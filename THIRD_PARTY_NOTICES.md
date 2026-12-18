# Third-party notices

Rowan is MIT OR Apache-2.0 (`LICENSE-MIT`, `LICENSE-APACHE`). This file lists the third-party libraries, programs,
fonts, icons and data that ship with Rowan or are built into it, with their licenses. A Windows build copies this file
next to `rowan.exe` as `THIRD_PARTY_NOTICES.txt`, and **Settings > About > Third-Party Licenses** opens it. The full
texts of the longer licenses ship beside it, in the `licenses` folder: `Rowan-MIT.txt`, `Apache-2.0.txt`,
`LGPL-3.0.txt`, `GPL-3.0.txt`, `OFL-1.1-Inter.txt`, `OFL-1.1-JetBrainsMono.txt` and `MPL-2.0.txt`.

Contents: Qt, and what Qt PDF carries; the libraries built into Rowan or shipped beside it; the PostgreSQL programs;
fonts, icons and data; test data that stays in this repository.

## Qt

Rowan uses **Qt 6** (Core, Gui, Widgets, Concurrent, Network, Svg, Pdf, PdfWidgets) under the **GNU LGPL v3**, linked
dynamically: the Qt DLLs sit next to `rowan.exe` unmodified, and you can replace them with your own build of the same
Qt version. Qt's source: https://download.qt.io/official_releases/qt/ . The LGPL v3 text is in
`licenses/LGPL-3.0.txt`, and the GPL v3 it builds on in `licenses/GPL-3.0.txt` (in this repository,
`third_party/qt/`).

### What Qt PDF carries (inside Qt6Pdf.dll)

Qt PDF includes a snapshot of **PDFium**, and PDFium includes code from other projects. For Qt 6.11, Qt lists these
(https://doc.qt.io/qt-6.11/qtpdf-licensing.html):

| Component | License |
|---|---|
| PDFium | BSD-3-Clause (text below) |
| The Chromium Project | BSD-3-Clause |
| Abseil | Apache-2.0 |
| FreeType | FreeType License (FTL) |
| fast_float | MIT |
| ICU | MIT, as Qt lists it (ICU's own license file is the Unicode License V3) |
| libjpeg-turbo | IJG, BSD-3-Clause and zlib |
| libpng | libpng License v2 |
| zlib | zlib |

Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved.

PDFium (https://pdfium.googlesource.com/pdfium/):

```text
Copyright 2014 The PDFium Authors

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

   * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.
   * Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following disclaimer
in the documentation and/or other materials provided with the
distribution.
   * Neither the name of Google Inc. nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Libraries built into Rowan or shipped beside it

| Component | Version | Used for | How it ships | License |
|---|---|---|---|---|
| libpq | from vcpkg | Talking to PostgreSQL | DLL | PostgreSQL License (text under PostgreSQL programs) |
| OpenSSL | 3 | SSL connections, SSH tunnels | DLL | Apache-2.0 (the text is in `LICENSE-APACHE`) |
| libssh2 | 1.11.1 | SSH tunnels | DLL | BSD-3-Clause (text below) |
| zlib | 1.3.2 | Gzip SQL exports, Excel workbooks | DLL | zlib (text below) |
| SQLite | from vcpkg | Rowan's own storage | DLL | Public domain |
| RapidJSON | from vcpkg | JSON imports | Headers only | MIT (text below) |
| QtKeychain | 0.17.0 | Passwords in Windows Credential Manager | Built in, static | BSD-3-Clause (text below) |
| KSyntaxHighlighting | 6.15.0 | SQL highlighting | Built in, static; library code only | MIT (text below) |
| ICU | Windows' own | Text encodings for imports | Windows' `icu.dll`, not shipped | Unicode License V3 |
| Microsoft Visual C++ Runtime | 14.52 (Visual Studio 2026, v145) | The C and C++ runtime Rowan and its libraries are built against | DLLs beside `rowan.exe` and in `pgtools\17` | Microsoft Visual Studio Distributable Code (below) |

Sources: https://www.postgresql.org/ · https://www.openssl.org/ · https://libssh2.org/ · https://zlib.net ·
https://sqlite.org/ · https://github.com/Tencent/rapidjson · https://github.com/frankosterfeld/qtkeychain ·
https://github.com/KDE/syntax-highlighting · https://github.com/unicode-org/icu

Of KSyntaxHighlighting, only the MIT library code in `src/lib` is compiled. Upstream's syntax definitions and themes
carry mixed licenses, some GPL, so none are used: Rowan ships its own definition and themes, under Rowan's license.
Of RapidJSON, only the headers are used. Its bin/jsonchecker test data (JSON License) and msinttypes (BSD, for
compilers older than Visual Studio 2013) aren't.

### libssh2

```text
Copyright (C) 2004-2007 Sara Golemon <sarag@libssh2.org>
Copyright (C) 2005,2006 Mikhail Gusarov <dottedmag@dottedmag.net>
Copyright (C) 2006-2007 The Written Word, Inc.
Copyright (C) 2007 Eli Fant <elifantu@mail.ru>
Copyright (C) 2009-2023 Daniel Stenberg
Copyright (C) 2008, 2009 Simon Josefsson
Copyright (C) 2000 Markus Friedl
Copyright (C) 2015 Microsoft Corp.
All rights reserved.

Redistribution and use in source and binary forms,
with or without modification, are permitted provided
that the following conditions are met:

Redistributions of source code must retain the above
copyright notice, this list of conditions and the
following disclaimer.

Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following
disclaimer in the documentation and/or other materials
provided with the distribution.

Neither the name of the copyright holder nor the names
of any other contributors may be used to endorse or
promote products derived from this software without
specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND
CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR
CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
OF SUCH DAMAGE.
```

### zlib

```text
Copyright notice:

(C) 1995-2026 Jean-loup Gailly and Mark Adler

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
claim that you wrote the original software. If you use this software
in a product, an acknowledgment in the product documentation would be
appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.

Jean-loup Gailly        Mark Adler
jloup@gzip.org          madler@alumni.caltech.edu
```

### RapidJSON

```text
Copyright (C) 2015 THL A29 Limited, a Tencent company, and Milo Yip.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### QtKeychain

```text
Copyright (C) 2011-2015 Frank Osterfeld <frank.osterfeld@gmail.com>, and the QtKeychain contributors

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the author may not be used to
   endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### KSyntaxHighlighting

Each source file names its copyright holders (Volker Krause and other KDE contributors) in its
`SPDX-FileCopyrightText` lines. The license, from upstream's `LICENSES/MIT.txt`:

```text
MIT License Copyright (c) <year> <copyright holders>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is furnished
to do so, subject to the following conditions:

The above copyright notice and this permission notice (including the next
paragraph) shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS
OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### Microsoft Visual C++ Runtime

`msvcp140.dll`, `msvcp140_1.dll`, `msvcp140_2.dll`, `vcruntime140.dll` and `vcruntime140_1.dll` ship beside `rowan.exe`,
and `vcruntime140.dll` also in `pgtools\17`, unmodified, from Visual Studio's `VC\Redist\MSVC\14.52.37025\x64\Microsoft.VC145.CRT`
folder. They are Microsoft's Distributable Code, which the Microsoft Software License Terms for Visual Studio allow to be
distributed with a program; the list of distributable files is at https://aka.ms/vs/18/redistribution . Copyright ©
Microsoft Corporation. All rights reserved.

## PostgreSQL programs

**pg_dump and pg_restore**, for Backup and Restore, run as separate programs. Rowan 0.1.0 ships PostgreSQL 17.12's, in
`pgtools\17` beside `rowan.exe`, with the DLLs they load. All are unmodified, from the PostgreSQL 17.12-2 Windows x64
binaries zip by EnterpriseDB (https://www.enterprisedb.com/download-postgresql-binaries , linked from
https://www.postgresql.org/download/windows/ ).

| Component | Version | Files in `pgtools\17` | License |
|---|---|---|---|
| PostgreSQL: pg_dump, pg_restore, libpq | 17.12 | `pg_dump.exe`, `pg_restore.exe`, `libpq.dll` | PostgreSQL License (below) |
| OpenSSL | 3.5.9 | `libcrypto-3-x64.dll`, `libssl-3-x64.dll` | Apache-2.0 (`licenses/Apache-2.0.txt`) |
| GNU libiconv | 1.15 | `libiconv-2.dll` | GNU LGPL v2 or later; shipped under the LGPL v3 (`licenses/LGPL-3.0.txt`) |
| GNU gettext libintl | 0.19.8 | `libintl-9.dll` | GNU LGPL v2.1 or later; shipped under the LGPL v3 (`licenses/LGPL-3.0.txt`) |
| LZ4 | 1.11.1 | `liblz4.dll` | BSD-2-Clause (below) |
| Zstandard | 1.5.7 | `libzstd.dll` | BSD-3-Clause, chosen from its BSD or GPLv2 dual license (below) |
| Microsoft Visual C++ Runtime | 14.52 | `vcruntime140.dll` | Microsoft Visual Studio Distributable Code (above) |

libiconv and libintl are linked dynamically and can be replaced with other builds of the same libraries. Their sources:
https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.15.tar.gz · https://ftp.gnu.org/pub/gnu/gettext/gettext-0.19.8.tar.gz .
If a source link stops working, open an issue at https://github.com/jeffreyfrederick/rowan/issues and the source will be provided.
The other sources: https://www.postgresql.org/ftp/source/v17.12/ · https://www.openssl.org/source/ ·
https://github.com/lz4/lz4/tree/v1.11.1 · https://github.com/facebook/zstd/tree/v1.5.7 .

PostgreSQL, pg_dump, pg_restore and libpq are under the PostgreSQL License:

```text
PostgreSQL Database Management System
(also known as Postgres, formerly known as Postgres95)

Portions Copyright (c) 1996-2026, The PostgreSQL Global Development Group

Portions Copyright (c) 1994, The Regents of the University of California

Permission to use, copy, modify, and distribute this software and its
documentation for any purpose, without fee, and without a written agreement
is hereby granted, provided that the above copyright notice and this
paragraph and the following two paragraphs appear in all copies.

IN NO EVENT SHALL THE UNIVERSITY OF CALIFORNIA BE LIABLE TO ANY PARTY FOR
DIRECT, INDIRECT, SPECIAL, INCIDENTAL, OR CONSEQUENTIAL DAMAGES, INCLUDING
LOST PROFITS, ARISING OUT OF THE USE OF THIS SOFTWARE AND ITS
DOCUMENTATION, EVEN IF THE UNIVERSITY OF CALIFORNIA HAS BEEN ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

THE UNIVERSITY OF CALIFORNIA SPECIFICALLY DISCLAIMS ANY WARRANTIES,
INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS FOR A PARTICULAR PURPOSE. THE SOFTWARE PROVIDED HEREUNDER IS
ON AN "AS IS" BASIS, AND THE UNIVERSITY OF CALIFORNIA HAS NO OBLIGATIONS TO
PROVIDE MAINTENANCE, SUPPORT, UPDATES, ENHANCEMENTS, OR MODIFICATIONS.
```

### LZ4

```text
LZ4 Library
Copyright (c) 2011-2020, Yann Collet
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice, this
  list of conditions and the following disclaimer in the documentation and/or
  other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### Zstandard

```text
BSD License

For Zstandard software

Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

 * Neither the name Facebook, nor Meta, nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Fonts, icons and data

| Component | Version | License | License text |
|---|---|---|---|
| Inter (Regular, Medium, SemiBold) | 4.1 | SIL OFL 1.1 | `ui-kit/resources/fonts/inter/OFL.txt` |
| JetBrains Mono (Regular, Italic) | 2.304 | SIL OFL 1.1 | `ui-kit/resources/fonts/jetbrains-mono/OFL.txt` |
| Lucide icons | 1.66.0 | ISC; some icons MIT, from Feather | below, and `ui-kit/resources/icons/LICENSE` |
| Mozilla CA certificate bundle (`cacert.pem`, as of 2026-10-20) | | MPL-2.0 | `third_party/cacert/LICENSE` |

The fonts are built into Rowan unmodified, under their original names, as the OFL allows; the user guide carries a
copy too (`docs/guide/assets/fonts`). Sources: https://github.com/rsms/inter · https://github.com/JetBrains/JetBrainsMono
· https://github.com/lucide-icons/lucide . The CA bundle is unmodified, from https://curl.se/docs/caextract.html , which
builds it from Mozilla's certdata.txt.

### Lucide

```text
ISC License

Copyright (c) 2026 Lucide Icons and Contributors

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

---

The following Lucide icons are derived from the Feather project:

airplay, alert-circle, alert-octagon, alert-triangle, aperture, arrow-down-circle, arrow-down-left, arrow-down-right, arrow-down, arrow-left-circle, arrow-left, arrow-right-circle, arrow-right, arrow-up-circle, arrow-up-left, arrow-up-right, arrow-up, at-sign, calendar, cast, check, chevron-down, chevron-left, chevron-right, chevron-up, chevrons-down, chevrons-left, chevrons-right, chevrons-up, circle, clipboard, clock, code, columns, command, compass, corner-down-left, corner-down-right, corner-left-down, corner-left-up, corner-right-down, corner-right-up, corner-up-left, corner-up-right, crosshair, database, divide-circle, divide-square, dollar-sign, download, external-link, feather, frown, hash, headphones, help-circle, info, italic, key, layout, life-buoy, link-2, link, loader, lock, log-in, log-out, maximize, meh, minimize, minimize-2, minus-circle, minus-square, minus, monitor, moon, more-horizontal, more-vertical, move, music, navigation-2, navigation, octagon, pause-circle, percent, plus-circle, plus-square, plus, power, radio, rss, search, server, share, shopping-bag, sidebar, smartphone, smile, square, table-2, tablet, target, terminal, trash-2, trash, triangle, tv, type, upload, x-circle, x-octagon, x-square, x, zoom-in, zoom-out

The MIT License (MIT) (for the icons listed above)

Copyright (c) 2013-present Cole Bemis

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Test data (in this repository, not shipped)

`tests/data/JSONTestSuite` is from JSONTestSuite (https://github.com/nst/JSONTestSuite), under the MIT License; the
text is in `tests/data/JSONTestSuite/LICENSE`:

```text
MIT License

Copyright (c) 2016 Nicolas Seriot

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
