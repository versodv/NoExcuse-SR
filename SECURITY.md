# Security Policy

## Supported Versions

Only the latest stable release of **NoExcuse-SR** receives security updates.

| Version | Supported |
| ------- | --------- |
| `2.2.x` (Latest) | Yes |
| `< 2.2.0` | No |

## Reporting a Vulnerability

Please **do not** report security vulnerabilities through public GitHub issues or discussions.

Instead, report them privately using GitHub's **Private Vulnerability Reporting**:

- [Report a vulnerability](https://github.com/versodv/noexcuse-sr/security/advisories/new)

When submitting a report, please include:

- Affected NoExcuse-SR version, GPU model, and Windows version
- Clear reproduction steps or a minimal proof of concept
- Expected impact (for example: memory corruption, arbitrary file write, DLL hijacking, or script injection)

As a solo developer, I aim to acknowledge reports within a few days, validate the issue, and coordinate a fix before public disclosure.

## Scope

### In Scope
- `NoExcuse-SR` DX12 upscaler DLL and native OptiScaler v10+ plugin
- Local shader cache builder and `%LOCALAPPDATA%\FSR412_RDNA3_Opt\` cache handling
- Standalone installer/uninstaller scripts (`install_game.bat`, `uninstall_game.bat`) and `.ini` / overlay config parsing
- GitHub Actions build and release workflows

### Out of Scope
- **Antivirus false positives** on unsigned binaries: verify the file against `SHA256SUMS.txt` on the official [Releases](https://github.com/versodv/noexcuse-sr/releases) page, or open a normal issue.
- **Anti-Cheat bans or detections:** NoExcuse-SR is strictly for single-player games. DLL proxies and runtime hooks can trigger anti-cheat systems.
- **Third-party or sibling projects:** report issues in [NoExcuse Launcher](https://github.com/versodv/noexcuse-launcher), [NoExcuse-FG](https://github.com/versodv/noexcuse-fg), [NoExcuse-QC](https://github.com/versodv/NoExcuse-QC), OptiScaler, or the official AMD FidelityFX SDK to their respective repositories.

## Verifying Official Releases

Official releases are published exclusively on [GitHub Releases](https://github.com/versodv/noexcuse-sr/releases) with `SHA256SUMS.txt` checksums (or installed directly via [NoExcuse Launcher](https://github.com/versodv/noexcuse-launcher)).
