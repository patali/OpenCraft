# OpenCraft user guide

OpenCraft operates the VSD StreamDock N4 Pro controller on a Mac. You do not
need the vendor software VSD Craft.

The pictures of the chapters, and the places of the buttons in the text, are
those of version 0.7.0. Version 0.8.0 has the same functions in a different
window. [The window of version 0.8.0](#the-window-of-version-080) gives the
place of each function.

Read the first two chapters in their order. Then use the other chapters when
you need them.

| Chapter | Contents |
|---|---|
| 1. [Install and first start](install.md) | Install OpenCraft, start it for the first time with a starter profile and ready profiles, the parts of the window, give the Accessibility permission for actions that send keys or mouse events, remove OpenCraft |
| 2. [Configure a key](first-key.md) | The main procedure: select a key, set its title, fill, icon, and action, and push the key. Also undo, copy and paste, the command palette (Command-K), and the keyboard. |
| 3. [Actions](actions.md) | The library, drag and drop, the test of an action, each action kind and its settings, the toggle, and the sequence |
| 4. [Knobs, touch bar, pages, and profiles](controls.md) | The other controls, more pages, folders of keys, the background of a page, more profiles, the profile settings, export and import, and the device settings |
| 5. [Operation in the background](background.md) | The menu bar item, the Settings window, the Dock icon, the start at login, and the files of OpenCraft |
| 6. [Faults and corrections](faults.md) | What to do when something does not operate, and the limits of OpenCraft |
| 7. [Privacy](privacy.md) | No network, no telemetry, and no account. OpenCraft stores your files on this Mac. What the setting for control by other programs permits. |
| 8. [Control by other programs](control.md) | Turn on the control, use the command `opencraft ctl`, install the skill for an agent, connect an agent through MCP, and what a program can and cannot do |

OpenCraft itself does not use the network. See [Privacy](privacy.md).

## The window of version 0.8.0

The window shows the device in the middle, a toolbar above it, and three
cards below it. The cards show the thing that you select: a control, the page,
or the device. The button "⋯" on a card opens a sheet with all its tools.
Escape closes a sheet, and shows the sheet that opened it.

![The sheet of an action with three steps](images/action-sheet.jpg)

| Function | Its place in version 0.8.0 |
|---|---|
| Select a control | Click a key, a bar panel, or a knob |
| Select the page | Click the groove below the knobs |
| Select the device | Click **Connected** or **Offline** in the toolbar |
| Title, fill, icon, and image of a key | The card **Appearance**. The button "⋯" has the font, the size, the position, all colours, the zoom and the position of the image, and **Copy to all pages**. |
| Two pictures of a toggle | The buttons **Off** and **On** at the top of the same sheet |
| Action of a gesture | The card **Action**: select the gesture, and click **Choose an action…**. The button "⋯" opens the form of the action. |
| Steps of a sequence or a cycle, functions of a knob, the two actions of a toggle | The form of the action. Click a step to open its form. **Back** goes to the list again. |
| Different actions for the two directions of a knob | The form of the action **Turn** |
| Library | The button "⋯" of the card **Quick Actions** |
| Profiles, folders, import, ready profiles | Click the name of the profile in the toolbar |
| Colour, linked applications, default title style, copy, export, and removal of a profile | The button "⋯" beside the profile in that sheet, or ⌃⌘P |
| Name, order, first page, copy, removal, and background of a page or a folder | Select the page |
| Brightness, screen off, haptic feedback, and knob lights | Select the device |
| Sidebar | ⌃⌘S. The window starts without the sidebar. |
| Settings | The gear in the toolbar, or ⌘,. The settings show in a sheet of the window. |
| All commands and shortcuts | ⌘K, and **Settings > Shortcuts** |

### Differences from version 0.7.0

Your profiles stay the same. The commands `opencraft ctl` and
`opencraft mcp` stay the same. These things are different:

- Version 0.8.0 needs macOS 15 or later.
- You cannot drag an action from the library to a control. Select the
  control, and click the action.
- The list of applications shows names and no icons.
- ⌘\\ hides and shows the cards. Version 0.7.0 used ⌥⌘I for the right
  panel.
- There are no right-click menus. The cards, the sheets, and ⌘K have their
  commands.
- Nobody tested version 0.8.0 with VoiceOver.
- While the menu of the menu bar item is open, the device waits. An input on
  the device runs its action when the menu closes. The slider
  **Brightness** in the menu also applies when the menu closes.

## Words in this guide

| Word | Meaning |
|---|---|
| Device | The StreamDock controller that is connected to the computer |
| Control | A part of the device that you operate: a key, a knob, a bar panel, or the touch bar |
| Key face | The display on a key |
| Title | The text on a key face or a bar panel |
| Fill | The colour of a key face or a bar panel |
| Touch bar | The long touch display between the keys and the knobs |
| Bar panel | One of the four parts of the touch bar. Each bar panel has its own image. |
| Gesture | One thing that you do to a control, for example push a key, turn a knob, or swipe on the touch bar |
| Action | The work that OpenCraft does for a gesture, for example open a URL |
| Binding | The link from one gesture on one control to one action |
| Page | One full set of key faces, bar panels, and bindings. The device shows one page at a time. |
| Folder | A set of keys outside the page cycle. The knobs, the touch bar, and the background stay those of the page. |
| Profile | A named set of pages |
| Background | The image or the colour of a page, on all of the display behind the key faces and the bar panels |
| Inspector | The tab of the right panel that shows the settings of the selected control, page, or device |
| Library | The tab of the right panel that shows all action kinds |
| Command palette | The search window of Command-K. It finds action kinds, controls, pages, profiles, and commands. |
| Settings window | The window of Command-comma with the options of OpenCraft |
