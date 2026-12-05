# Dynarmic

The optional Windows x64 computation backend uses Dynarmic 6.7.0 from
https://github.com/azahar-emu/dynarmic, commit
`a46601580d5512d324104f985b5f0209dc980ddc`. The source is fetched only when
`STONE_DYNARMIC=ON`; the normal build does not require it. CMake selects the A64 frontend, disables upstream tests and LLVM,
enables executable-memory protection support, and retains optimized Debug native
sources with debug information, as for Stone's existing executor.

`cmake/PatchDynarmic.cmake` applies one reviewed Windows W^X adaptation to the
fetched A64 emitter: exception-callback metadata publication is bracketed by
`EnableWriting` and `DisableWriting` after prelude publication. The pinned
upstream otherwise writes that selector after its containing pages become RX.
The adaptation preserves executable/readable publication and rejects an
unexpected source body instead of silently applying to another version.

Dynarmic's core uses the BSD Zero Clause license, retained as
`licenses/dynarmic/LICENSE.txt` by the `stone-graphics` installation component.
The fetched source's original notices and individual file headers are
authoritative. The upstream test suite is not linked or distributed.

The pinned Dynarmic commit records these build submodules:

| Dependency | Commit | License |
| --- | --- | --- |
| fmt | `7b273fbb541c7c9058800bc613f4291274b2d26e` | MIT |
| mcl | `5fc4beaf331037649b10625736b41365defb4f50` | MIT |
| robin-map | `054ec5ad67440fcd65e0497e5a27ef31f53fcc7f` | MIT |
| Xbyak | `8c0098b69f95d02dea47efcdd42ab5aa2d03c72d` | BSD 3-Clause |

Their original notices are installed in corresponding subdirectories of
`licenses/dynarmic/`. Boost Container, ICL and Variant headers are selected by
the existing vcpkg baseline and use the Boost Software License 1.0. Stone's
existing Zydis target is reused with its formatter enabled for Dynarmic's
disassembly support; no second decoder is fetched.

For an offline build, set CMake's `FETCHCONTENT_SOURCE_DIR_STONE_DYNARMIC` to an
already checked-out copy of this commit, with the four submodules initialized.
Do not use an unreviewed source override for distributed builds.

Dynarmic documents approximations in floating-point status, some misaligned
accesses and exclusive-monitor behavior. The initial adapter admits only
straight-line integer computation; these operations and all memory/system
boundaries retain Stone's existing executor. See [execution configuration and
limits](../runtime/arm64-translation-cache.md#optional-dynarmic-computation-backend).
