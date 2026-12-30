# 0050: A model can have a plan of its body, and the window draws the model from it

- Status: Proposed
- Date: 2026-12-30

## Context

The window paints the controller. The rig of
[decision 0049](0049-drawn-controller-follows-the-layout.md) gets the numbers
of the parts from the layout event, and puts the parts in the arrangement of
the N4 Pro: the keys in rows, the bar panels below them, and the knobs in one
row below those.

The facts:

- The macrodeck does not have this arrangement. Its touch display is at the
  left of the rear edge. Its keys stand in a well in front of the display.
  Its knobs are in one column at the right. See
  [kb/macrodeck.md](../kb/macrodeck.md#the-body).
- A key of the macrodeck has a screen that is smaller than its cap. The key
  of the drawn rig has its artwork on the full face.
- The window showed the macrodeck with the materials of the drawn rig, and
  with its knobs in a row. The user did not see the device that is on the
  desk. Principle 1 of [DESIGN.md](../DESIGN.md#1-principles) says that the
  canvas shows the real device.
- The descriptor had the place of a surface on the display. It did not have
  the place of a part on the body. Decision 0049 names this as the data that
  a different arrangement needs.
- The shell has no check for a model (rule 4 of
  [ARCHITECTURE.md](../ARCHITECTURE.md#5-rules)).

## Decision

### 1. The descriptor can have a plan of the body

`Descriptor.body` is `Option<BodyPlan>`. The plan is the body seen from
above. Each length is in tenths of a millimetre. The start of `x` is the left
edge of the body, and the start of `y` is its rear edge.

| Field | Meaning |
|---|---|
| `width`, `depth`, `corner` | The size of the body, and the radius of its corners |
| `plate` | The plate around the display and the keys |
| `display` | The window of the display that the device draws by itself. `.None` if the model has no such display. |
| `well` | The well in which the keys stand |
| `key`, `key_pitch_x`, `key_pitch_y` | The cap of the key in row 1 and column 1, and the distance to the next key in each direction |
| `key_screen` | The screen of a key, from the left rear corner of its cap |
| `knob_x`, `knob_y`, `knob_pitch_x`, `knob_pitch_y` | The centre of the knob in row 1 and column 1, and the distance to the next knob in each direction |
| `colors` | The colours of the shell, the plate, a key, a knob, and the top of a knob |

- The row and the column of a key and of a knob are in the `Position` of
  the control. Row 1 is the rear row, and column 1 is at the left.
- The knobs of the macrodeck now have their real positions: one column, with
  knob 3 in row 1 and knob 1 in row 3. Before, the descriptor gave them as
  one row.
- A model with `.None` gets the arrangement of decision 0049.

### 2. The layout event carries the plan

`DeviceLayout.body` is the plan of the descriptor. The shell reads the plan
from the layout event only. It has no table of models.

### 3. The rig puts each part at its place on the plan

`rig_shape` puts the plan in `RigShape`. `deck_rig(mode, shape)` then gives a
rig from the plan:

- One length of the plan becomes the same length in each direction of the
  picture: 0.325 design units for each tenth of a millimetre. A key of 22 mm
  then has the width of a drawn key. A body that is too large for the
  picture gets a smaller scale.
- The body, the plate, the glass of the display, the well, the keys, and the
  knobs get the places and the sizes of the plan.
- The drawn rig of the appearance gives the look: the height of the walls of
  a key, the knob, the ring of a knob, and the perspective.
- The name of a knob stays below its knob. If the rows of knobs are near to
  each other, the ring becomes smaller, so that the name has room.

### 4. The painter gives the parts the colours of the plan

- A material gets the hue of its plan colour, and keeps its light and its
  shade. Thus the body looks as the other parts of the window do, in the
  two appearances.
- The glass of the display is dark. The window does not have the picture of
  that display: the device draws it
  ([decision 0046](0046-display-that-a-device-draws.md)).
- The artwork of a key with a screen is on the screen. The colour of such a
  key is the colour of its screen, and its cap keeps the key colour of the
  plan.
- A screen with no colour has the tone of a plain key of the appearance.
  Thus the ink of the appearance shows on it: light ink on a dark screen in
  the dark appearance, and dark ink on a light screen in the light
  appearance.
- The picture of a knob comes from the shape of the model. The window paints
  it again when a device of a different model connects.

### 5. A model with no plan does not change

The rig and the painter use the plan only if the layout has one. The picture
of the deck and the picture of a knob of the N4 Pro are the same as before,
bit for bit.

## Rejected alternatives

- **One drawn rig for each model.** A new model would be new code in the
  shell. Decision 0049 rejected it for the same reason.
- **One word for the side of the knobs.** A value such as "below" or "right"
  does not give the place of the display, the size of a key, or the screen
  of a key. Each new arrangement would need a new word and new code.
- **A plan for the N4 Pro also.** Its two drawn rigs were made by hand, one
  for each appearance, and their sizes are different. A plan would change
  its picture. The N4 Pro can get a plan when a decision needs one.
- **The picture of the display in the window.** The device draws that
  display. The engine has its facts, not its picture.
- **A photograph of the device.** A photograph does not change with the
  appearance, and the artwork of the keys does not fit its perspective.

## Results

- The window shows the macrodeck with the arrangement and the colours of the
  real pad, in the two appearances.
- A new model with a plan needs no change to the shell, if its body has one
  plate, at most one display of its own, keys with equal distances in one
  well, and knobs with equal distances.
- The window tests check, for each model with a plan, that each part is at
  its place and in the body, and that a click selects the control that the
  painter put there. A test of the device layer checks that each part of a
  plan is on the body.
- A plan has no place for bar panels and no place for the touch area for
  swipes. A model with a plan and with those parts gets them below the keys
  and at the front edge. Add the places to the plan when a model needs them.
- A body has one radius for all its corners, and the size of a knob comes
  from the drawn rig. The window shows the face of a body flat: it does not
  show a stand.
- The colours of the macrodeck are from the drawing of its case. Nobody
  compared them with the printed pad. See
  [kb/macrodeck.md](../kb/macrodeck.md#not-known).
