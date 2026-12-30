# 0049: The drawn controller of the window follows the layout

- Status: Proposed
- Date: 2026-12-30

## Context

The window of the Blood version paints the controller: the body, the pockets
of the keys, the glass of the touch bar, the groove, and the knobs
([decision 0044](0044-blood-replaces-rust.md)). The painter is
`pkg/app/hardware_tex.blood`. The places of the parts are in `DeckRig` in
`pkg/app/deck_rig.blood`.

The facts:

- The painter had the numbers of the N4 Pro as constants: 5 columns, 4 bar
  panels, and 4 knobs. The two drawn rigs, one for each appearance, have
  the sizes for those numbers.
- The shell gets the surfaces and the controls of the model in the layout
  event. Section 7 of [DESIGN.md](../DESIGN.md#7-parts-from-data) says that
  the device drawing comes from that event, with no check for a model
  (rule 4 of [ARCHITECTURE.md](../ARCHITECTURE.md#5-rules)).
- A model with a different number of keys got the picture of the N4 Pro.
  The picture and the click targets did not agree. The macrodeck has 6
  keys in 2 rows, 3 knobs, and no touch bar
  ([decision 0045](0045-device-model-on-a-stream-of-bytes.md)).

## Decision

### 1. The shape comes from the layout

`rig_shape` counts the parts of the layout event. The result is `RigShape`.

| Field | Source in the layout |
|---|---|
| `columns`, `rows` | The key faces: the rows by their position from top to bottom, and the largest number of key faces in one row. 1 at least. |
| `panels` | The number of bar panels |
| `knobs` | The number of knobs |
| `strip` | True if the model has a touch bar |

The shell has no table of models and no check for a model name.

### 2. The rig is fitted to the shape

`deck_rig(mode, shape)` gives the drawn rig of the appearance, with its
parts placed for the shape.

- The size of a key, of a bar panel, and of a knob stays. The body becomes
  narrower or wider, and shorter or longer, around them.
- A model with no bar panel has no glass of a touch bar. A model with no
  touch bar has no groove. A model with no knob has no band for the knobs.
- The knobs stay in one row below the display. When the body is narrow, the
  distance between two knobs becomes smaller.
- The body stays in the middle of the picture.
- `RIG_REFERENCE` is the shape that the two drawn rigs were made for: 5
  columns, 2 rows, 4 bar panels, 4 knobs, and a touch bar. For this shape
  the rig comes back with no change. Thus the picture of the N4 Pro is the
  same as before, bit for bit.

### 3. The painter and the textures use the shape

- The painter reads the numbers from `rig.shape`. The three constants are
  gone.
- The texture of the deck is painted again when the shape of the layout
  changes, for example when a device of a different model connects. The
  textures of the preview tile and of the backdrop do not depend on the
  shape.
- The click targets and the painted parts use the same rig. A window test
  clicks each control of each model of the descriptor table at the place
  where the painter put it.

### 4. A picture of each model with no device

`opencraft --headless-render <file.png> --model <model>` draws the window
for a model of the descriptor table. It opens no window and no device. A
model other than the first one gets a title on each key in place of the
starter profile.

## Rejected alternatives

- **One drawn rig for each model.** A new model would be new code in the
  shell. The procedure in
  [ADDING-A-DEVICE-MODEL.md](../ADDING-A-DEVICE-MODEL.md) says that the
  shell does not change.
- **A scale of the whole picture.** The parts of a model with few keys
  would become very large, and a key would have a different size in the
  window for each model.
- **The place of each part in the descriptor, for each model.** The
  descriptor has the place of a surface on the display, not the place of a
  knob on the body. A model whose knobs are not below the display needs
  that data. [Decision 0050](0050-plan-of-the-body-of-a-model.md) adds it
  for such a model. The N4 Pro keeps the arrangement of its drawn rigs.

## Results

- A new model with keys in rows, with or without bar panels, a touch bar,
  and knobs, gets a correct picture with no change to the shell.
- The window tests run on each model of the descriptor table.
- A shape that needs a larger body than the picture does not fit. No model
  of the table has such a shape.
- The knobs of a model with no plan of its body are always one row below
  the display, and a display that a device draws by itself
  ([decision 0046](0046-display-that-a-device-draws.md)) is not in its
  picture. The limit is in
  [ADDING-A-DEVICE-MODEL.md](../ADDING-A-DEVICE-MODEL.md#limits).
- A model with a different arrangement gets a plan of its body. See
  [decision 0050](0050-plan-of-the-body-of-a-model.md). The macrodeck has
  one.
