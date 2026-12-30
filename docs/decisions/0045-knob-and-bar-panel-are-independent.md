# 0045: A knob and the bar panel above it are independent controls

- Status: Accepted
- Date: 2026-12-30

## Context

Decision [0029](0029-window-layout.md) joined a knob and the bar panel above
it. The selection of a knob showed the appearance of the bar panel, and a
copy or a removal of the knob included the bar panel. The colour of the knob
light was only in the device settings. The owner selected a knob to change
its light, and got the colours of the bar panel.

## Decision

- The selection of a knob shows only the knob: its light and its actions.
  The bar panel gets no outline.
- The colour of the light stays a device setting. The card of the knob and
  its menu change the colour of that one light.
- Copy, Paste, Copy to All Pages, and Clear of a knob are for the actions of
  the knob only. The bar panel has its own copy.
- The action of a knob still shows its result on the bar panel. Decision
  [0013](0013-action-feedback-on-a-surface.md) does not change.

This record replaces these parts of decision 0029: the dashed outline and
the help line for a selected knob (section 8), the section "Bar panel *N*"
of the knob (section 10), and the content of a knob in the clipboard
(section 13).

## Results

- Each control has one set of data, so a change to a knob cannot change a
  bar panel.
- To copy a knob together with its bar panel, the user makes two copies.
