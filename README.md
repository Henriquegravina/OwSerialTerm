# OwSerialTerm

**English** · [Português (Brasil)](README.pt-BR.md)

A serial terminal for Linux where you and an AI (Claude Code, for example) use
the **same port at the same time**, and you see everything that happens.

![OwSerialTerm window](docs/screenshot-en.png)

| On screen     | Where it comes from                              |
|---------------|--------------------------------------------------|
| blue          | what you sent                                    |
| red           | what the AI, scripts or `owsterm` sent           |
| theme colours | the device's answer                              |

## Features

- Terminal emulation by [QTermWidget](https://github.com/lxqt/qtermwidget), with
  its colour schemes and the Konsole ones installed on your system.
- Port, baud rate, data bits, parity, stop bits and flow control; DTR, RTS,
  BREAK; automatic reconnection when a USB adapter comes back.
- MCP server and command line client for AI tools and scripts.
- You decide what the AI may send: **Free**, **Confirm each send** (default) or
  **Blocked**.
- Device echo painted with the sender's colour, or local echo.
- Interface in English and Brazilian Portuguese; more languages can be added.

## Build

Dependencies on Fedora:

```sh
sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel qt6-qtserialport-devel \
    qt6-qttools-devel qt6-linguist qtermwidget-devel qt6-qttranslations
```

Other distributions need the equivalents: Qt 6 (Widgets, SerialPort, Network,
LinguistTools), QTermWidget for Qt 6, CMake 3.21+ and a C++20 compiler.

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build        # uses a simulated serial port, your ports are not touched
```

Optional install in `~/.local`: `cmake --install build --prefix ~/.local`

To open `/dev/ttyUSB*` and `/dev/ttyACM*`, your user must belong to the
`dialout` group (`sudo usermod -aG dialout $USER`, then log in again).

## Use

```sh
./build/owserialterm                        # choose port and baud rate in the window
./build/owserialterm /dev/ttyUSB0 -b 115200
```

| Control        | Purpose |
|----------------|---------|
| **AI sending** | Applies to everything arriving through the API. Reading is always allowed. In confirm mode, a send without an answer within 60 s is refused. |
| **Echo**       | *Colour device echo* paints what the device sends back; *Local echo* writes what was sent, for devices that do not echo. |
| **Options**    | Serial settings and what Enter and Backspace send. |
| **Device**     | DTR, RTS, BREAK, reconnection and LF handling. |
| **Appearance** | Font, sender colours and language. |

Shortcuts: `Ctrl+Shift+C`/`V` copy and paste, `Ctrl+Shift+F` find,
`Ctrl+Shift+K` clear, `Ctrl+Shift+S` save history, `Ctrl+Shift+B` BREAK,
`Ctrl+Shift+H` help.

## Using it with an AI

**Help → Prompt for the AI** gives you a ready-made prompt that teaches the AI
how to work with the port, and the command below with the right path.

### Claude Code (MCP)

Register the server once, then start a new Claude Code session with the window
open:

```sh
claude mcp add --scope user owserial -- "$PWD/build/owsterm" mcp
```

| Tool            | Purpose                                            |
|-----------------|----------------------------------------------------|
| `serial_status` | port, baud rate, permission to send                |
| `serial_send`   | send text or hex and return the answer             |
| `serial_read`   | read the device output (with a cursor)             |
| `serial_wait`   | wait for a regular expression, e.g. during boot    |

Other MCP clients can run the same `owsterm mcp` command over stdio.

### Command line

```sh
owsterm status
owsterm send "uname -a" --expect '\$ $'
owsterm send --hex 03                 # Ctrl+C
owsterm read
owsterm wait "login:" --timeout 30000
owsterm send --json "help"            # full answer as JSON
```

Exit codes: `0` ok, `1` error or send denied, `2` wrong usage,
`3` the expected text did not appear.

## Languages

The interface follows the system language. To choose another one, use
**Appearance → Language** (applied on the next start), or for a single run:

```sh
OWSERIAL_LANG=pt_BR ./build/owserialterm
```

### Adding a language

1. Create the translation file (Spanish in this example):

   ```sh
   /usr/lib64/qt6/bin/lupdate -locations none -source-language en -target-language es \
       src cli -ts translations/owserialterm_es.ts
   ```

2. Translate it with Qt Linguist: `linguist-qt6 translations/owserialterm_es.ts`.
3. Build again. The language shows up in the menu by itself.

After changing texts in the sources, run the same `lupdate` command to refresh
each file. `ctest` fails if a translation is incomplete or loses a placeholder.

## How it works

```
 keyboard ──► owserialterm ──► serial port
                  ▲  │
   local socket   │  └──► screen (QTermWidget)
                  │
   owsterm ───────┘◄── Claude Code (MCP over stdio)
```

The socket is `$XDG_RUNTIME_DIR/owserialterm.sock` (override with
`OWSERIAL_SOCKET`). The protocol is one JSON object per line.

| Path                    | Contents                                  |
|-------------------------|-------------------------------------------|
| `src/serialsession.*`   | serial port, reconnection, output history |
| `src/echocolorizer.*`   | colouring by sender                       |
| `src/controlserver.*`   | local API and send permissions            |
| `src/mainwindow.*`      | interface                                 |
| `cli/owsterm.cpp`       | command line client and MCP server        |
| `translations/`         | one `.ts` file per language               |
| `tests/`                | unit and end-to-end tests                 |

## Limitations

- Recognising the echo is a heuristic: if the device rewrites the line or takes
  more than 1.5 s to echo, the text may stay uncoloured.
- If the AI sends while you are in the middle of a line, the device receives
  both mixed. Use *Confirm* or *Blocked* when that matters.
- Only your user can reach the socket, but any of your programs can use it, and
  the sender's name is declared by the client itself.
- One window at a time serves the API.

## License

It uses QTermWidget (GPL-2.0-or-later); the project follows the same license.

## Credits

Developed by Henrique Gravina. Made with the help of [Claude](https://claude.com/claude-code).
