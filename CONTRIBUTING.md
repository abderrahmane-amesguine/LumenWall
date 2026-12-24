# Contributing to LumenWall

Thanks for your interest in contributing to LumenWall. Bug reports, compatibility testing, documentation improvements and code contributions are welcome.

## Before you start

- Search [existing issues](https://github.com/abderrahmane-amesguine/LumenWall/issues) before opening a new one.
- For substantial changes, open an issue first so the proposed approach can be discussed.
- Keep pull requests focused. Large changes are easier to review when split into logical pieces.

## Reporting bugs

When opening an issue, include:

- Windows version and build.
- CPU and GPU model, including graphics driver version when relevant.
- LumenWall version or commit.
- Steps to reproduce the problem.
- Expected and actual behaviour.
- Relevant logs, screenshots or short recordings, if available.

Remove personal information from logs and screenshots before posting.

## Making changes

1. Fork the repository and create a branch for your change.
2. Make the smallest coherent change that addresses the issue.
3. Follow the existing C++20 style and project structure.
4. Avoid adding third-party dependencies without discussing them first.
5. Build on Windows with Visual Studio 2022 and the Windows SDK.

Build with:

```powershell
.\scripts\build.ps1
```

Or:

```powershell
cmake --preset windows-release
cmake --build --preset windows-release --parallel
```

Please test the affected behaviour on real Windows hardware where possible. Rendering, HDR, video decoding and desktop attachment can vary by Windows version, GPU and driver, so mention the environment and tests performed. Do not claim tests passed unless you ran them.

## Pull requests

A pull request should:

- Explain the problem and proposed solution.
- Link related issues.
- Describe the tests performed and their results.
- Include screenshots or recordings for visible UI/rendering changes.
- Note compatibility impact or known limitations.

By submitting a contribution, you agree that it may be distributed under the repository's MIT License.

## Questions

For questions or design discussions, open a [GitHub Discussion](https://github.com/abderrahmane-amesguine/LumenWall/discussions) if Discussions are enabled, or create an issue.
