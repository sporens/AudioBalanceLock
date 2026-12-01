
## XAML desktop edition

The XAML edition uses WPF on .NET 10 and the Fluent system theme. It builds single-file executables for Windows ARM64, x64, and 32-bit x86.

Install the .NET 10 SDK and LLVM-MinGW. Pass the path to LLVM-MinGW's `bin` directory when building.

```powershell
.\ui\build.ps1 -Architecture x86 -ToolchainDirectory C:\tools\llvm-mingw\bin
.\ui\build.ps1 -Architecture x86 -FrameworkDependent -ToolchainDirectory C:\tools\llvm-mingw\bin
```

The self-contained build is placed in `releases\xaml-single-x86`. The compact build is placed in `releases\xaml-compact-x86` and requires the x86 .NET 10 Desktop Runtime. Use `-Architecture x64` or `-Architecture arm64` for those platforms.
