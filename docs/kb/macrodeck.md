# The macrodeck

Last update: 2026-12-30

The macrodeck is a pad that a contributor made. It is not a product. Its
firmware obeys the StreamDock commands of
[streamdock-protocol.md](streamdock-protocol.md), but the pad is not a HID
device: the computer reaches it on a stream of bytes. The decisions are
[0045](../decisions/0045-device-model-on-a-stream-of-bytes.md),
[0046](../decisions/0046-display-that-a-device-draws.md), and
[0048](../decisions/0048-animation-on-a-surface.md).

All facts with the label **Source** are from the firmware, the simulator,
and the drawing of the case of the pad, as the descriptor and the transport
of OpenCraft have them. OpenCraft in the language Blood operated the real
pad on one day, 2026-12-30. See [Not known](#not-known).

## Identity

| Fact | Confidence | Source |
|---|---|---|
| The pad is a serial device over USB. Its port has a name that starts with `cu.usbmodem` and that has the text `MACRODECK`. | Source | Firmware |
| OpenCraft opens the serial port in the raw mode, at 115 200 baud | Measured | `pkg/stream/src/stream_macos.c` |
| The version text starts with `macrodeck 1`. The pad gives it as the answer to the frame type `0x02`. | Measured | Simulator, 2026-12-30 |
| A pad that can hold more than 4096 bytes gives its send window at the end of the version text: `macrodeck 1 w=32768` is a send window of 32 768 bytes. An older firmware gives `macrodeck 1` only. | Source | Firmware |
| The simulator of the pad listens on a TCP port. It obeys the same frames. | Measured | Simulator, 2026-12-30 |
| The model identifier in OpenCraft is `macrodeck`. The model has no USB identity of a HID device. | Measured | `pkg/core/device.blood` |
| OpenCraft in the language Blood opened the serial port of the real pad with the address `serial`, and the socket of the touch display gave the line `pad on`. OpenCraft gives that line only after the pad gave its version text. OpenCraft printed no note and no error. | Measured | One run, 2026-12-30 |
| OpenCraft as a bundle in the Applications folder, started with `open` and with no variable `OPENCRAFT_MACRODECK` in its environment, opened the serial port of the real pad and made the socket of the touch display. The address was the default address of the descriptor. | Measured | One run, 2026-12-30: the environment of the process from `ps`, its open files from `lsof` |
| A start at login gives OpenCraft no variable of a shell: launchd starts the program with the arguments of the agent. See [macos-start-at-login.md](macos-start-at-login.md). Nobody started the pad build at login. | Inference | The facts of the agent in that file |

## Physical layout

| Fact | Confidence | Source |
|---|---|---|
| 6 keys in 2 rows of 3. Each key has its own display. | Source | Firmware |
| Keys 1 to 3 are the front row, from left to right. Keys 4 to 6 are the rear row. | Source | Firmware |
| 3 knobs in one column at the right of the keys, with knob 1 at the front. The user can turn and push each knob. | Source | Firmware |
| One touch display, at the rear of the keys. The pad draws it by itself. | Source | Firmware |
| The pad has no knob lights and no haptic feedback. The commands for them do nothing. | Source | Firmware |
| While no host operates the pad, it shows pages of its own. With no frame for 30 seconds, the pad goes back to them. The keep-alive of the protocol prevents that. | Source | Firmware |

## The body

The plan of the body in the descriptor (`macrodeck_body` in
`pkg/core/device.blood`) has these lengths, as whole tenths of a millimetre. The
decision is [0050](../decisions/0050-plan-of-the-body-of-a-model.md). The
lengths are for the body seen from above, with the keys at the front.

| Fact | Confidence | Source |
|---|---|---|
| The body is 130.9 mm wide and 123.4 mm deep. The rear corners have a radius of 8 mm, and the front corners have a radius of 5 mm. The plan has 6.5 mm for all corners. | Source | Drawing of the case |
| A plate is around the touch display and the keys. It is 79.15 mm wide and 115.4 mm deep, 4 mm from the left, the rear, and the front edge of the body. | Source | Drawing of the case |
| The window of the touch display is 59.45 mm wide and 45.2 mm deep. It is 13.85 mm from the left edge and 8.3 mm from the rear edge of the body. | Source | Drawing of the case |
| The keys stand in a well of 71.3 × 56.5 mm, in front of the display. | Source | Drawing of the case |
| The cap of a key is 21.9 mm wide and 26.25 mm deep. From one key to the next: 23.5 mm in a row, and 27.85 mm from the rear row to the front row. | Source | Drawing of the case |
| The window of the screen of a key is 16.0 × 16.0 mm. It is in the middle of the width of the cap, 7.4 mm from the rear edge of the cap. | Source | Drawing of the case |
| The knobs are 27.85 mm apart. Their column is 108.45 mm from the left edge of the body. Knob 3 is 33.85 mm from the rear edge. | Source | Drawing of the case |
| The face of the pad has an angle of 40° to the desk: the pad has a stand. | Source | Drawing of the case |
| In the drawing, the shell is blue, the plate is dark grey, the caps of the keys and the knobs are black, and the top of a knob is light green. The plan has these colours. | Source | Drawing of the case |

## Surfaces

| Fact | Confidence | Source |
|---|---|---|
| Key face N is in slot N, for N from 1 to 6 | Source | Firmware |
| A key face is 128 × 128 pixels. The format is JPEG. The image is not turned. | Source | Firmware |
| The pad has no background surface and no bar panel | Source | Firmware |
| The pad shows a slot image when the image has arrived. The commit command `STP` does nothing. | Source | Firmware |
| The positions of the key faces in the descriptor (160 pixels from one key to the next) are only the places in a picture of the pad. Each key has its own display. | Inference | `pkg/core/device.blood` |
| The lowest brightness value that the descriptor permits is 5 | Source | Firmware |
| The firmware also has 3 panels on the touch display, in slots 7 to 9, one for each knob. The descriptor does not use them: the pad draws the touch display by itself. | Source | Firmware |
| A slot image has 128 KiB at most. The pad drops an image that stops in the middle for 2 seconds. | Source | Firmware |

## Controls and input codes

The input report has the format of the StreamDock protocol: the code at
byte 9 and the state at byte 10.

| Control | Codes | Confidence | Source |
|---|---|---|---|
| Key N (1 to 6) | N | Source | Firmware |
| Knob N (1 to 3): turn left, turn right, push | `0x10` + N, `0x20` + N, `0x30` + N | Source | Firmware |

- A knob sends one report for a push, and no report for the release.
- A knob has no feedback surface. The readout of a knob is on the touch
  display.
- The pad also sends reports for a touch on the touch display (code
  `0x50`), and for a tap on one of 3 panels of it (codes `0x41` to `0x43`).
  The descriptor has no control for these codes.

## The frame

One frame is `COBS(type, body…, CRC high, CRC low)`, and then one `0x00`
byte.

| Fact | Confidence | Source |
|---|---|---|
| Consistent overhead byte stuffing (COBS) removes each `0x00` from the frame. Thus `0x00` is always the end of a frame. | Source | Firmware |
| The CRC is CRC-16/CCITT-FALSE of the type and the body: polynomial `0x1021`, start value `0xFFFF`. The high byte is first. | Source | Firmware |
| A frame with a wrong CRC is not valid. OpenCraft drops it, and reads the next frame. | Measured | `pkg/core/stream_tests.blood` |
| The pad has a receive buffer. OpenCraft sends one send window of bytes at most, and then waits for the answer to a frame of the type `0x02`. The pad answers when it has read all bytes before that frame. The send window is 4096 bytes, or the number that the pad gives in its version text. | Source | Firmware |

| Type | Direction | Body |
|---|---|---|
| `0x01` | To the pad | One output report, with no report ID and no zero bytes at its end |
| `0x02` | To the pad | Empty. The pad answers with its version text. |
| `0x03` | To the pad | One display message, as text |
| `0x81` | From the pad | One input report, with no zero bytes at its end |
| `0x82` | From the pad | The version text |
| `0x83` | From the pad | One display event, as text |
| `0x8F` | From the pad | A note for a log, as text |

The firmware has one more type, `0x04`, for the setup of the hardware.
OpenCraft does not send it.

## The touch display

| Fact | Confidence | Source |
|---|---|---|
| The touch display is not a surface. The pad gets what it shows as display messages: lines of text with a tab between two fields. | Source | Firmware |
| A display message has 1000 bytes at most | Source | Firmware |
| The display shows 8 names of a list. OpenCraft sends 24 characters of a name at most. | Source | Firmware |
| A display event is one line of text of 90 bytes at most | Source | Firmware |
| The pad sends the display event `hello` when its display starts, and when a host starts to operate the pad. The host then sends each fact. | Source | Firmware |
| The pad sends the display events `profile N` and `page N` when the user selects a profile or a page on the display. N is the index from 0. | Source | Firmware |
| The cover picture of the display is a transfer of the background command with the layer value `0xC0`, for a picture of 96 × 96 pixels. The data is a JPEG or a PNG. | Source | Firmware |

The display messages that OpenCraft sends are in
[decision 0046](../decisions/0046-display-that-a-device-draws.md#3-the-host-of-the-display-is-a-shell).

## The animation command

The StreamDock protocol entry has no command for an animation that the
device keeps. The pad has one.

| Fact | Confidence | Source |
|---|---|---|
| The command is `ANI`. After the command name: the length of the data (4 bytes, high byte first), the slot (1 byte), the number of frames (1 byte), and the time of one frame in milliseconds (2 bytes, high byte first). | Source | Firmware |
| The data is, for each frame: the length of the image (4 bytes, high byte first), and the image. It goes in parts of 1024 bytes, as the data of an image transfer. | Source | Firmware |
| The pad shows the frames one after the other, again and again, with no command from the computer, until the slot gets a different image or animation | Source | Firmware |
| The pad shows the first frame when the data of the animation is there. It decodes the other frames on its second processor, one animation after the other, while it reads the keys and the bytes from the computer. An animation starts when its last frame is decoded. An older firmware decodes all frames first, and reads no key during that time. | Source | Firmware |
| The pad keeps 24 frames for one slot at most, and one transfer has 1 MiB of data at most. The pad keeps each frame with no compression: 32 KiB for one key face. It has 5 MiB for all frames. | Source | Firmware |
| The simulator kept an animation of 12 frames on key 1 and a pulse of 10 frames on key 2. It reported 0.8 MB of 5.0 MB frame memory in use. | Measured | Simulator, 2026-12-30 |
| A pad with a send window of 32 768 bytes took 60 animations with 412 559 bytes of data each in 60 s from a test program. That is 400 KB in one second. In that time the test program sent 6045 service lines, one after each 4 KB, and the pad gave an answer to each of them. The buffer of the pad was not full at any time, and the pad did not start again. | Measured | Real pad, 2026-12-30 |
| A change to a page with an animation of 4 to 24 frames on each of the 6 keys, 1.13 MB of data together, with OpenCraft in the language Blood: each key showed its still image 0.4 s to 0.5 s after the change. The pad had all data 3.1 s to 3.3 s after the change, and all 6 animations ran 4.5 s to 4.6 s after it. The longest time in which the pad read no key was 0.19 s. The time for the animations is from the frame rate that the pad gives for each key: the pad gives the first value 1 s after the animation starts. | Measured | Real pad with a send window of 32 768 bytes, 3 runs, 2026-12-30 |
| The same change with a firmware that decoded the frames one at a time between its other work, on one processor: all 6 animations ran 6.0 s after the change. The longest time in which the pad read no key was 0.17 s. | Measured | Real pad with a send window of 32 768 bytes, 2 runs, 2026-12-30 |
| The same change with the older firmware (a send window of 4096 bytes, and all frames of an animation decoded before the next read) and with no still images first: all 6 animations ran 9.4 s after the change, and the last key was empty until then. The longest time in which the pad read no key was 0.85 s. | Measured | Real pad, 2 runs, 2026-12-30 |
| With the older firmware, a test program that had 6191 bytes on the way with no answer stopped the serial port of the pad. With 5160 bytes on the way, the port was correct. | Measured | Real pad, 2 runs, 2026-12-30 |
| The USB driver in the framework of the firmware does not set the size registers of the two transmit FIFOs that the pad uses. The registers keep their power-on values, and each packet from the pad goes through the memory of all FIFOs of the USB chip. With that layout, a pad that gave answers of 76 bytes during the transfer of animations stopped its answers after 11 to 40 of them, in each run. The computer told the pad again and again to clear the endpoint for the answers, and then it read no more bytes from the pad until the pad started again. The pad continued to read. | Measured | Real pad, 2026-12-30 |
| The firmware sets the layout of the transmit FIFOs each time the driver opens an endpoint. With that correction, the pad gave 24 784 answers one after the other during the transfer of 50 MB, and OpenCraft started 8 times with no new USB connection. | Measured | Real pad, 2026-12-30 |

## Not known

- What the real pad shows with OpenCraft in the language Blood. In the one
  run with the real pad, nobody compared the keys and the touch display of
  the pad with the window. All other measurements are with the simulator.
- The colours of the printed pad. The colours of the plan are from the
  drawing of the case.
- Why the serial port of a pad with the older firmware stops when 6191
  bytes are on the way with no answer. The layout of the transmit FIFOs is
  a possible cause. Nobody did that test again after the correction.

## Sources

- The firmware, the simulator, and the drawing of the case of the
  macrodeck, in the repository of its maker. The repository has no public
  address.
- `pkg/core/device.blood`, `pkg/core/stream.blood`, and
  `pkg/core/protocol.blood`.
