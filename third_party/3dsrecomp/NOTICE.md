# 3dsrecomp (generated code)

The 3DS games' code libraries in a release (`code/<title id>.dll`, `.so` on Linux) are built from C code that
3dsrecomp generates from the game's executable: https://github.com/fearkov/3dsrecomp, commit `73b8f9c` (2026-10-31).
That code includes 3dsrecomp's runtime header (`recomp.h`), which the generator writes out with it. Nothing from
3dsrecomp is kept in this repository: developers run it locally (docs/15-mh4u-plan.md, M1).

3dsrecomp declares the MIT license in its `Cargo.toml` (`license = "MIT"`); the repository has no LICENSE file of its
own, so the standard MIT text follows.

```
MIT License

Copyright (c) the authors of 3dsrecomp (https://github.com/fearkov/3dsrecomp)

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
