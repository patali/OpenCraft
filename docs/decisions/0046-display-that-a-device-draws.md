# 0046: A display that a device draws by itself gets facts, and gives choices

- Status: Proposed
- Date: 2026-12-30

## Context

The macrodeck has a touch display that is not a surface. The pad draws it by
itself: the names of the profiles and of the pages, a readout for each knob,
and facts from other programs of the computer, for example the weather. The
user can select a profile or a page on it. See
[kb/macrodeck.md](../kb/macrodeck.md#the-touch-display).

The facts:

- The engine draws surfaces. It has no image for this display, and it must
  not get code for one model (rule 4 of
  [ARCHITECTURE.md](../ARCHITECTURE.md#5-rules)).
- What the display shows is what a shell shows: the profiles, the pages, and
  the name of the action of a control. What the user selects on it is an
  engine command that a shell also sends.
- The engine holds the connection to the device
  ([decision 0045](0045-device-model-on-a-stream-of-bytes.md)). A different
  program cannot write to the device at the same time (rule 1).

## Decision

### 1. The descriptor has the facts of the display

`stream.display` of the descriptor is `OwnDisplay`. It is data (rule 4).

| Field | Meaning | The macrodeck |
|---|---|---|
| `list_limit` | The display shows this number of names of a list | 8 |
| `name_limit` | The longest name in a display message, in characters | 24 |
| `cover_layer` | The layer value of the transfer with the cover picture | `0xC0` |
| `cover_side` | The side of the cover picture, in pixels | 96 |
| `socket_variable` | The environment variable with the path of the socket for other programs | `OPENCRAFT_MACRODECK_BRIDGE` |
| `socket_name` | The name of the socket file, if the variable has no value | `macrodeck-bridge.sock` |

### 2. Two frame types carry text

A display message goes to the device in a frame of the type `0x03`. A
display event comes from the device in a frame of the type `0x83`. Each one
is a line of text of 1000 bytes at most. A tab is between two fields. The
transport does not read the text.

### 3. The host of the display is a shell

`DisplayHost` in `pkg/programs/display_host.blood` is one more shell of the
engine, as the window and the menu bar item are. It gets the facts from the
mirror of the engine events, and its choices are engine commands. The engine
has no code for it.

The host sends a display message only for a fact that changed:

| Display message | Fact |
|---|---|
| `profiles<TAB>n=N<TAB>active=I<TAB>p0=NAME…` | The names of the profiles of the model |
| `pages<TAB>n=N<TAB>active=I<TAB>g0=NAME…` | The names of the pages of the active profile |
| `knob<TAB>i=N<TAB>name=NAME<TAB>value=V<TAB>text=TEXT` | The name of the action of knob N on the active page, and the text and the level of the last feedback of that action. `<TAB>show=1` at the end: the display shows the readout of the knob now. |

The device forgets the facts when its display starts again. It then sends
the display event `hello`, and the host sends each fact again.

The display events `profile N` and `page N` are the choices of the user. The
host makes the engine command `SelectProfile` or `SelectPage` from each one.

### 4. Other programs use a socket of the host

A program on the computer connects to a Unix domain stream socket of the
host. The socket is that of `LineServer` in
`pkg/programs/line_server.blood`, with the rules of
[decision 0047](0047-live-key-and-its-socket.md#2-the-handler-and-its-socket):
the path from an environment variable or in the directory for temporary
files of the user, the mode `0600`, and lines of UTF-8 text.

From a program to the host:

| Line | Meaning |
|---|---|
| A line of text | One display message. The device gets it with no change. A line of more than 1000 bytes is dropped. |
| `!cover <hexadecimal digits>` | The cover picture of the display: the bytes of a JPEG or a PNG, 131 072 bytes at most |

From the host to each program:

| Line | When |
|---|---|
| `pad on` | The device is ready for display messages. The program then sends each fact that it has. A program that connects while the device is ready gets this line immediately. |
| `pad off` | The connection to the device is gone |
| `event <text>` | One display event of the device |

- While the device is not ready, the host drops the lines of the programs.
- The host keeps 256 lines for the device at most, and it moves 16 lines to
  the device in one turn. Thus the lines of a program cannot hold the input
  of the user.
- A model with no `stream.display` has no host and no socket. The N4 Pro has
  none.

### 5. No thread, and one exception to rule 2

The host has no thread and does not wait for a program. The application
calls `DisplayHost.turn` in the loop of the window, between the calls of the
engine. Thus no write of the host is between the header and the data of a
transfer of the engine.

The host writes its display messages and the cover picture through
`StreamDevices`, the state of the transport layer. Rule 2 says that a shell
does not call the device layer. This is an exception:

- The host does not open a device, and it does not read a report.
- It writes only the frame type `0x03`, and the transfer of the cover
  picture. The engine sends none of them.
- Only a model with `stream.display` has such writes.

## Rejected alternatives

- **The display is a surface.** The engine would draw a touch display that
  the pad already draws, and the pad could not show a fact from a different
  program.
- **Engine commands and engine events for a display message.** This is the
  way with no exception to rule 2. It puts text for one device model through
  the engine, which does not read it. With one model that has such a
  display, the cost is more than the result. See "Results".
- **The other programs write to the serial port.** Two processes cannot
  operate one device (rule 1).
- **A thread for the socket.** The Blood application has no thread for
  device I/O. A thread would write between two reports of the engine.

## Results

- The profiles, the pages, and the knobs are on the touch display with no
  code for the model in the engine.
- A program that shows a fact on the display needs no change to OpenCraft.
- The programs of the user can write on the display, and they get each
  display event. They cannot read or change a profile through this socket.
- The protocol has no promise of stability, as the control socket has none
  ([decision 0040](0040-control-socket.md)).
- Look at this decision again when a second model has such a display, or
  when device I/O moves to its own thread. Then an engine command and an
  engine event for a display message are the correct way.
