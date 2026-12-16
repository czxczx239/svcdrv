# svcdrv

![language](https://img.shields.io/badge/language-C-blue) ![license](https://img.shields.io/badge/license-MIT-green)

A Windows service and driver browser

## What it does

svcdrv lists the services and drivers that the Service Control Manager
knows about, with their type, current state, start type and the path of
the binary that implements them. The `info` command shows the full
record of one entry, including the account it runs under and its
dependencies.

The tool falls back from `EnumServicesStatusEx` to the older
`EnumServicesStatus`, because the newer function fails with
`ERROR_MORE_DATA` on some systems no matter how large the buffer is.

## Building

The project builds with the LLVM toolchain and the Windows SDK:

```bat
build.bat
```

The result is `build\svcdrv.exe`.

## Usage

```
svcdrv list [all|services|drivers]
svcdrv info <name>
```

## Examples

```
svcdrv list drivers
svcdrv info EventLog
```

## Requirements

- Windows 10 or newer
- LLVM with `clang-cl.exe` and `lld-link.exe`
- The Windows 10 SDK
- Administrator rights for the commands that touch disks, physical
  memory or the registry

## License

MIT. See [LICENSE](LICENSE).
