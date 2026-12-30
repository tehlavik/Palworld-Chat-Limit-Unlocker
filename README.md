# Palworld-Chat-Limit-Unlocker

Increase or reduce Palworld's chat character limit. Choose the limit in a
small configuration file; no game executable file is permanently modified.

**Platform:** Windows 64-bit, with a compatible UE4SS installation.

## For players

### Install

1. Install the mod with your mod manager, or copy the `ChatLimitUnlock` folder
   into `Pal\Binaries\Win64\ue4ss\Mods`.
2. Make sure the mod folder contains `enabled.txt`, a `Scripts` folder, and
   the supplied files inside `Scripts`.
3. Start the game.

If you already use UE4SS, you do not need to replace it or change your other
mods. This mod is intended to run alongside them.

### Choose your chat limit

Open `Scripts/config.txt` and change `ChatLimit`:

```ini
ChatLimit=512
```

The allowed range is **1–65535**. The default configuration is 512. Set it
to `128` to use the game's original limit. Save the file and fully restart
Palworld for the change to take effect.

The maximum configurable limit is 65,535 characters. 
This has been tested successfully, including sending and displaying a message 
at the full limit. Extremely long messages may still be affected by UI 
performance or other game-side limitations.

The configured number is a character limit as enforced by the three known
native checks. Some Unicode text may use more than one UTF-8 byte per
character, and other game systems or servers may impose their own limits.

### Diagnostics

Diagnostics are **off by default**. Most players should leave them off.

If support asks you to collect troubleshooting information, edit these
settings in `Scripts/config.txt`, then restart the game:

```ini
NativeDiagnostics=false
ChatDiagnostics=false
VerboseLogging=false
```

- `NativeDiagnostics`: records signature checks, patch preparation, memory
  protection changes, writes and verification.
- `ChatDiagnostics`: enables read-only hooks that record message lengths as
  text moves through the chat pipeline. It does not record message contents.
- `VerboseLogging`: adds extra native diagnostic detail. It is most useful
  when `NativeDiagnostics` is enabled.

The mod always records a short startup summary and whether the patch was
activated. Native troubleshooting details are written to
`ChatLimitUnlock.native.log` beside the helper DLL. UE4SS/Lua messages appear
in the UE4SS console or log. Logs stay on your computer; the mod does not
upload them.

## Troubleshooting

### The game starts, but the limit does not change

1. Check that `ChatLimitUnlock` is enabled in UE4SS or your mod manager.
2. Check that `Scripts/config.txt` contains a valid `ChatLimit` value.
3. Fully exit and restart the game; changing the file while the game is
   running does not reapply the patch.
4. Look for `PATCH ACTIVE` in the UE4SS console.
5. If it reports `PATCH NOT ACTIVE`, enable `NativeDiagnostics=true`, restart,
   and inspect `ChatLimitUnlock.native.log`.

### The native log reports a signature mismatch or ambiguous match

The game executable may have changed, or another component may have modified
the relevant code. Do not try to force the patch. Keep the mod disabled and
provide the native log, the Palworld version, and the UE4SS version when
reporting the issue. A diagnostic-only scan can help determine whether the
three known patch locations are still uniquely identifiable.

### Chat diagnostics show a shorter message than expected

Enable `ChatDiagnostics=true` and compare the reported lengths at the
different chat stages. This can help distinguish an input-side limit from a
later filtering, receiving, or display-side restriction. The diagnostic hooks
are observational; they do not alter the message or attempt to bypass other
limits.

### What to include in a support report

Please include:
- The Palworld version and whether it is the Steam or Microsoft Store/Xbox
  release, if known.
- The UE4SS version and build/fork, if known.
- Your `ChatLimit` setting.
- The relevant UE4SS console output and `ChatLimitUnlock.native.log`.
- Whether the problem occurs with other chat-related mods disabled, if you
  can safely test that.

Review logs before sharing them. They should not contain chat message text,
but you should still check for information you do not want to publish.

## For modders and researchers

### How it works

The native helper locates three known instructions in the Palworld process
and changes their 32-bit immediate values to the configured limit:

1. Two outgoing truncation limits in the `APalPlayerState::EnterChat` path.
2. One incoming message-length validation limit in the receiving chat path
   (`FUN_142fc7040` in the examined executable).

The helper scans for instruction-context signatures, requires a unique match
for each site, checks the expected original value (128), and validates all
three sites before writing. It then changes the immediates, reads them back,
flushes the instruction cache, and restores the original page protections.
If preflight checks fail, it refuses to patch.

The patch is runtime-only. Restarting the game discards the in-memory changes;
the executable on disk is not edited.

### Important limitations

- This implementation is for Windows x64 and the tested UE4SS Lua/native
  module-loading environment. It is not a Linux/Proton build.
- The signatures and instruction layout are version-dependent. A successful
  match on one executable does not establish compatibility with later game
  updates.
- The patch does not suspend all game threads while writing. There is a small
  theoretical instruction-write race during application; test in
  single-player and avoid applying it during active chat traffic.
- The configured range is a 16-bit unsigned value, not a promise that every
  value is safe or accepted by the UI, network transport, server, filtering
  service, or other mods. Very large limits may expose unrelated constraints.
- The Steam/Microsoft Store label in the environment summary is a path-based
  heuristic, not authoritative store detection.

### Source layout

```text
ChatLimitUnlock/
├── enabled.txt
├── CMakeLists.txt
├── README.md
├── src/
│   └── ChatLimitUnlock.cpp
└── Scripts/
    ├── main.lua
    ├── config.txt
    ├── Diagnostics.lua
    └── ChatLimitUnlock.dll   # build output
```

`main.lua` reads the configuration, loads the native helper, calls its
`chat_limit_apply`, `chat_limit_status`, and `chat_limit_restore` exports,
and optionally loads `Diagnostics.lua`. The Lua diagnostics use read-only
UE4SS hooks. The native helper owns signature scanning and memory patching.

### Build

Use a Windows x64 Visual Studio developer environment with CMake and MSVC:

```bat
cmake -S . -B build -A x64
cmake --build build --config Release
```

The expected output is `build\out\Release\ChatLimitUnlock.dll`. Place the DLL
in `Scripts` beside `main.lua` and `config.txt`. Keep the source tree and
build directory out of the installed mod folder.

### Reverse-engineering notes

The three patch targets were identified in the examined Palworld executable:

| Purpose | Instruction / immediate location (RVA) |
|---|---:|
| Outgoing truncation 1 | `0x03236A2D` |
| Outgoing truncation 2 | `0x03236A6A` |
| Incoming length check | `0x02FC733D` |

These RVAs are reference points for the examined executable, not hard-coded
addresses used as the sole compatibility check. The implementation uses
signatures and validates the expected instruction context and original
immediate. The incoming check compares the message length excluding its
terminating wide character.

The diagnostic scan is intentionally non-mutating. It can be used to check
whether the signatures remain unique and whether the expected original
immediates are present before attempting a patch. Do not treat a scan pass as
proof that the game is otherwise compatible.

