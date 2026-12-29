# cmd_help

Single-source-of-truth CLI help workflow for the Basis Universal command-line tools.

- **Authoritative sources & generated headers:**
  - `cmd_help/cmd_help.txt` -> `../basisu_tool_help.h` (`basisu`, `--tool basisu`)
  - `cmd_help/pack_help.txt` -> `../basisu_pack_tool_help.h` (`basisu_pack`, `--tool pack`)
  - `cmd_help/unpack_help.txt` -> `../basisu_unpack_tool_help.h` (`basisu_unpack`, `--tool unpack`)
  - `cmd_help/image_help.txt` -> `../basisu_image_tool_help.h` (`basisu_image`, `--tool image`)
- **Format:**
  - Each source file contains `@@SHORT_BEGIN` .. `@@SHORT_END` (the concise default help for `-help`, capped at 80 columns) followed by `@@TOPIC <name> | <summary> | <aliases>` blocks for `-help <topic>` and `-help all` (`-help_all`).
  - Do **not** include the runtime version/copyright banner or `Usage:` line; each tool's `.cpp` prints those dynamically.
  - Generated headers are auto-chunked at <= 4,000 UTF-8 bytes per string literal on newline boundaries; do not edit them directly.
- **Regenerate all tool headers after editing any `cmd_help/*.txt`:**
  ```sh
  python cmd_help/process.py
  ```
  To regenerate a single tool only:
  ```sh
  python cmd_help/process.py --tool pack
  ```
- **Verify sync and formatting rules across all tools (CI / pre-commit check):**
  ```sh
  python cmd_help/process.py --check
  ```
