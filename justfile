# Task runner for the repo: https://github.com/casey/just
#   winget install Casey.Just      (or: cargo install just / scoop install just)
#
# `just` with no arguments lists the recipes.

# PowerShell on Windows, so recipes read like the commands in CLAUDE.md.
set windows-shell := ["powershell.exe", "-NoLogo", "-NoProfile", "-Command"]

python := if os_family() == "windows" { "python" } else { "python3" }

[private]
default:
    @just --list

# Build just the game and start it, on the assets in this folder: edit a mood (F3) or a shader (F5) and reload it live.
run *ARGS: _configure
    cmake --build build --config Release --target SlopPhysics
    .\build\Release\SlopPhysics.exe --root=. {{ARGS}}

# Build everything: the game, the tests and the tools.
build: _configure
    cmake --build build --config Release

# Build everything and run the tests. `just test -R grid_test` runs one suite.
test *ARGS: build
    ctest --test-dir build -C Release --output-on-failure {{ARGS}}

# Only the first time; after that the build re-runs CMake itself when it has to.
_configure:
    if (!(Test-Path build/CMakeCache.txt)) { cmake -S . -B build }

# Pre-PR pass: clang-format changed lines, clang-tidy changed files, ruff changed tools/ scripts, build, ctest.
code_cleanup *ARGS:
    {{python}} tools/code_cleanup.py {{ARGS}}

# Same checks, but change nothing. Fails if anything needs formatting.
code_check *ARGS:
    {{python}} tools/code_cleanup.py --check {{ARGS}}

# AddressSanitizer build in build-asan/, then every ctest suite under it.
asan:
    cmake -S . -B build-asan -DSLOP_ASAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
    cmake --build build-asan --config RelWithDebInfo --parallel
    ctest --test-dir build-asan -C RelWithDebInfo --output-on-failure
