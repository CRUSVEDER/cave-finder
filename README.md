# Code Cave Finder

A fast and modern Windows GUI utility for scanning Portable Executable (PE) files (like `.exe` and `.dll`) to locate code caves. Code caves are regions of empty or unused space (typically null bytes) within a binary's sections that can be used for reverse engineering, patching, and binary analysis.

## Features

- **PE Parsing**: Analyzes PE headers to identify sections and memory characteristics.
- **Detailed Metrics**: 
  - Calculates Cave Entropy.
  - Determines the Distance to OEP (Original Entry Point).
  - Displays section memory permissions (Read, Write, Execute).
- **Customizable Scanning**:
  - Filter by minimum cave size (in bytes).
  - Option to exclusively search within executable memory sections (e.g., `.text`).
- **Hex Editor Integration**: Double-click a cave entry to instantly open the target binary in your favorite Hex Editor (e.g., HxD, 010 Editor).
- **CSV Export**: Export all discovered code caves and their metadata to a `.csv` file for external analysis.
- **Modern UI**: Features a clean Win32 API graphical interface with built-in Dark Mode support and visual striping for easy reading.

## Requirements

- Windows OS (Windows 7 or newer)
- C++11 (or newer) compatible compiler (MSVC is recommended)
- Windows SDK (Requires linking against `User32.lib`, `Comdlg32.lib`, `Uxtheme.lib`, `Shell32.lib`, etc.)

## Compilation

If you are using MSVC (Visual Studio), you can compile the `codefinder.cpp` file directly. The source code includes standard `#pragma comment(lib, ...)` directives to link the required Windows libraries automatically.

```cmd
cl.exe /EHsc /MD /O2 codefinder.cpp user32.lib gdi32.lib advapi32.lib comdlg32.lib uxtheme.lib shell32.lib
```

*Note: You may need to ensure your development environment is set up for Win32 GUI subsystem compilation depending on your IDE.*

## Usage

1. Launch `Code Cave Finder`.
2. **Drag and Drop** a target PE file into the application window, or use the file picker.
3. Set your desired **Minimum Size** (in bytes).
4. (Optional) Check the **Exec only** box to only find caves in executable sections.
5. Click **Scan**.
6. The list will populate with all found caves, showing their Raw Offset, RVA, Size, and more.
7. Right-click or use the UI to **Export to CSV**, or double-click an entry to configure and open your Hex Editor.

## Configuration

Settings such as Dark Mode preference, Executable-only filtering, and your selected Hex Editor path are automatically saved to a `config.ini` file in the same directory as the executable.

## Disclaimer

This tool is intended for educational purposes, reverse engineering, and binary analysis. Ensure you have proper authorization before analyzing or modifying compiled binaries.
