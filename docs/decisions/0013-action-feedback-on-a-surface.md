# 0013: An action changes a surface with feedback data, and the engine makes the image

- Status: Accepted
- Date: 2026-11-12

## Context

Rule 8 says that a handler can send a message to change a surface at any
time. The first use is the sound volume action: the bar panel shows the
level. Rule 10 says that the engine holds the necessary state of each
surface. Rule 11 says that the engine makes the image one time, for the
device and for the shell.

A handler could send pixels. But then each handler needs code for text and
for the size of each surface, and a handler in a different process sends
much data for each change.

A knob has no display. On the N4 Pro, each knob is below one bar panel.

## Decision

**Feedback is data.** A handler sends a Feedback message for one of its
bindings. The feedback has these parts, and each part is optional:

| Part | Meaning |
|---|---|
| Label | A text. It replaces the label of the surface while the feedback applies. |
| Level | A value from 0 to 100. The engine draws it as a bar. |

A Feedback message with no feedback removes the feedback of that binding.

Note (2026-11-21): [decision 0042](0042-gesture-timers.md) added one more
optional part:

| Part | Meaning |
|---|---|
| Step | The index from 0 of the step that the next Invoke runs. The engine sends it to the shell and does not draw it, thus rule 11 does not change. |

The engine sends `Event::Step { binding, step }` when the part changes. The
value is `None` when the feedback is removed or the binding disappears. The
engine forwards the data and reads no settings (rule 8).

Note (2026-12-30): [decision 0047](0047-live-key-and-its-socket.md) added two
more optional parts, for a key that shows the state of a different program:

| Part | Meaning |
|---|---|
| Fill | A colour. It replaces the fill colour of the surface while the feedback applies. The automatic colour of the label and of the icon follows it, as it follows the fill colour of the profile. The image and the icon of the surface stay on it. A surface with this part does not show the page background. |
| Pulse | Yes or no. Yes asks for the attention of the user: the fill of the surface fades to a darker colour and back, one time in each second. |

The handler gives only these data. It sends no frames and it has no timer:
the engine makes the pulse.

- On a device model that shows an animation by itself
  ([decision 0048](0048-animation-on-a-surface.md)), the engine sends the
  surface as an animation of 10 frames of 100 ms. The first frame is the
  still image. The fill then goes to 30 % of its light and back, as a smooth
  wave. A model that keeps fewer than 10 frames gets fewer, for the same
  time of 1 second.
- A fill that is too dark for a darker colour, for example black, fades to
  a lighter colour and back.
- A pulse with no fill part fades the fill colour of the surface. A surface
  with no fill colour fades the part of the page background behind it.
- The label, the icon, the image, the level bar, and the frame of the state
  On do not fade. The label and the icon keep the colour that they have on
  the still image, in all frames.
- A device model that shows only still images gets the still image with
  the fill. The shell gets that same still image from each model (rule 11):
  the pulse is not in the image for the shell.
- A surface with an animated picture keeps the animation of its picture,
  with the fill, and has no pulse.

The device repeats the frames by itself. Thus a pulse uses no processor time
of the computer after the engine sent it.

**The surface.** The feedback of a binding shows on the feedback surface of
its control. For a control that has a display, this is its surface. For a
knob, the descriptor names the surface: on the N4 Pro, knob N has bar panel
N. The handler does not name a surface, and it does not know the size of a
surface. If the control has no feedback surface, the engine ignores the
feedback.

**The engine makes the image.** The engine holds the feedback of each
binding in memory. It makes the image of the surface from the content in the
profile and from the feedback, in the same code that makes each other image.
It sends the image to the device and to the shell.

- The feedback is not in the profile file. The handler gets Appear again
  after a start and sends the feedback again.
- If two bindings have the same feedback surface, for example turn left and
  turn right of one knob, the newest feedback shows.
- The engine removes the feedback of a binding when the binding is gone or
  changed.
- A handler that wants the feedback for a short time only removes it after
  that time.

## Results

- The device and the window show one image (rule 11), and the engine can
  draw each surface again at any time (rule 10).
- A handler is small. It needs no image code and no text code.
- All actions look the same on the device.
- A plug-in sends little data.
- A handler cannot draw a picture of its own. When an action needs that, add
  an optional image part to the feedback. The old handlers stay correct.
- The descriptor gets one new field for a control: the feedback surface.
