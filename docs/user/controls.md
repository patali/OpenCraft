# Knobs, touch bar, pages, and profiles

## The gestures of each control

You select a control in the device picture. Then you set an action on the
card of the action, below the device. Each gesture can have a different
action. The procedure is in
[Configure a key](first-key.md#4-set-an-action).

| Control | How to select it | Gestures |
|---|---|---|
| Key | Click its key face | Press, Release, Long (long press), Double (double press) |
| Knob | Click the knob below the bar panels | Turn (turn left and turn right), Push. |
| Bar panel | Click the bar panel | Tap |
| Touch bar | Click the groove below the knobs. This selects the page: the swipes are part of the page. | Swipe left (**Swipe L**), Swipe right (**Swipe R**) |

## Key gestures

For the exception to these rules on a key that holds a hotkey, see
[Hold a hotkey](actions.md#hold-a-hotkey).

- **Press** runs when you push the key down if the key has no **Long press**
  or **Double press** action.
- **Release** belongs to that press. It runs when you lift your finger on a
  key with no **Long press** or **Double press** action.
- **Long press** runs when you hold the key down for 0.5 s. It runs before
  you lift your finger. **Press** and **Release** do not run. If you release
  the key before that time, **Press** and **Release** run in that order,
  if the key has no **Double press** action.
- **Double press** runs if you push the same key again less than 0.3 s
  after the first release. **Press** and **Release** do not run. If you do
  not push again in that time, **Press** and **Release** run in that order.
  If you operate a different control during that time, the two actions run
  before the action of that control.

The device stays awake while you hold a key down.

## The device picture

The middle of the window shows the device. Each key face and each bar panel
shows the same image as the device. The knobs are below the bar panels.
Knob 1 is below bar panel 1.

| Part | What it shows |
|---|---|
| A green outline | The selected control. At the start, the selected control is the key at the top left. |
| A plus (+) on a key face | The key has no title, no fill, no icon, no image, and no action |
| A dashed border and "Drop here" | The control below the pointer during a drag from the library, or the key face below the pointer during a drag of a key. See [Drag an action onto a control](actions.md#drag-an-action-onto-a-control) and [Move or swap a key](first-key.md#move-or-swap-a-key). |
| The ring of a knob | The colour of the knob light, when the knob lights are set to **Colours** |
| A glow | The control that you operate on the device now |
| The groove below the knobs | The page. Click it to select the page. It has a green outline when the page is selected. |

![The device picture with knob 2 selected](images/knob.jpg)

To see the cards of the page, click the groove, or an empty part of the
window beside the device. See [The cards of the page](#the-cards-of-the-page).

The device shows the same page as the window. If the window is small, the
device picture and the cards are smaller.

## Knobs

Assign [Multi-function knob](actions.md#multi-function-knob) to use one action
for both turn directions and Push. The card then shows **Functions**.

1. Click a knob, for example **CH 01**. This is knob 1.
2. On the card of the action, click **Turn**, and set an action. See
   [Actions](actions.md). The action is for a turn to the left and for a
   turn to the right.
3. Click **Push**, and set the action for a push of the knob.

### Turn

**Turn** sets one action for the two turn directions. OpenCraft
keeps two actions in the profile: one for the turn to the left and one for
the turn to the right.

- Some actions have a direction, for example **Sound volume**. The form
  then shows **Direction**:
  - **Right is up**: a turn to the right makes the sound louder, and a turn
    to the left makes it quieter.
  - **Left is up**: the other way.
- A change to a setting in the form changes the two actions. One undo
  (⌘Z) removes the change from the two actions.
- An action with no direction gets the same settings for the two turns.

To set a different action for each direction, click **Set left and right
apart** in the form. The card then shows one gesture for each direction. The
actions do not change. If the two actions agree again, the form
shows **Join left and right**. Click it to see **Turn** again.

The card shows the two directions also when the two actions are different,
for example when they have different settings, or when only one turn has
an action.

### The light of a knob

1. Click the knob.
2. On the card **Light**, click a colour. The last circle opens all colours.
   Or right-click the knob, and select **Light Colour…**.

The colour is for this knob only. But if the lights show the effect or are
off, a colour also sets the mode **Colours** for all knob lights. The
colours are device settings: they are the same on all pages and in all
profiles. The mode and the brightness of the lights are in the
[device settings](#device-settings).

### The bar panel above a knob

A knob and the bar panel above it are two controls. Each one has its own
actions, and a change to one does not change the other. To change the title,
the fill, the icon or the tap of the bar panel, click the bar panel.

### How a knob operates

- Each click of a turn does the action one time. A fast turn does the action
  many times.
- A knob has no display. The action of a knob shows its result on the bar
  panel above the knob. For example, the sound volume shows a bar on bar
  panel 1 for knob 1.
- A knob has no "release" gesture.

## The touch bar

The touch bar is one long touch display. OpenCraft shows it as four bar
panels. Each bar panel has its own title, fill, and icon or image, as a
key face does.

There are two types of touch gesture:

| Gesture | Control | Where |
|---|---|---|
| Tap | One bar panel | The action of the bar panel that you touch |
| Swipe left, Swipe right | The touch bar | The same action on all of the touch bar. A swipe has no position. |

To set the action of a tap:

1. Click a bar panel in the device picture.
2. Set the title, the fill, the icon, and the action, as for a key. See
   [Configure a key](first-key.md).

To set the action of a swipe:

1. Click the groove below the knobs. The cards show the page.
2. On the card **Touch bar · Action**, click **Swipe L** or **Swipe R**, and
   set an action. A good action for a swipe is "Change the page".

Sometimes the device does not identify a touch as a tap or as a swipe. Then
nothing occurs. Touch again.

## Pages

A page is one full set of key faces, bar panels, and bindings. The device
shows one page at a time. A profile has one page or more.

The toolbar shows the pages of the active profile. The page with the lighter
button is the active page. The sidebar shows the pages below the name of the
profile, with the position of each page. To show the sidebar, click the
button at the left end of the toolbar, or push ⌃⌘S.

![The sidebar with the pages and the folders of a profile](images/sidebar.jpg)

| To do this | Do this |
|---|---|
| Show a different page on the device | Click the page in the toolbar or in the sidebar |
| Add an empty page | Click **+** in the toolbar, or **Add a page** in the sidebar. The new page becomes the active page. |
| Copy a page | Click **Duplicate** on the card of the page. Or right-click the page in the sidebar, and select **Duplicate**. The copy goes after the last page and becomes the active page. |
| Give a page a different name | Click the name on the card of the page. Or double-click the page in the sidebar. Type the name, and push Return. |
| Move a page up or down in the list | Click the arrows on the card of the page. Or drag the page in the sidebar. Or right-click it, and select **Move Up** or **Move Down**. |
| Select the page that the profile starts with | Click **Make first** on the card of the page. Or right-click the page, and select **Show First**. |
| Remove a page | Click **Remove…** on the card of the page. Or right-click the page, and select **Remove**. Then click **Remove**. A profile keeps one page at the minimum. |

The toolbar has space for some pages only. If the profile has more pages, a
button at the end of the pages opens the sidebar with all of them.

When you edit a name, push Escape to keep the old name. A click outside the
name keeps the new name. A name cannot be empty.

To hide the pages of the active profile in the sidebar, click the arrow at
the left of its name. Click the arrow again to show them.

When you click a page, the device shows that page also. To change the
page from the device, set the action "Change the page" on a control. Use the
same control on each page, so that you can always go to the next page. See
[Change the page](actions.md#change-the-page).

Example: on each page, set "Swipe left" of the touch bar to "Next page", and
"Swipe right" to "Previous page".

### Folders

A folder is a set of keys that is not a page. The device shows the keys of
the folder, and it keeps the knobs, the touch bar, and the background of
the page under the folder. The sidebar shows each folder under the pages,
at the same level as a page. A folder has a folder icon in place of
the page number.

![A folder is open. The toolbar shows the way back to the page Apps.](images/folder.jpg)

| To do this | Do this |
|---|---|
| Add a folder | Click **Add a folder** in the sidebar. Or click the name of the profile in the toolbar, and click **+** at the right of **FOLDERS**. The new folder opens. Key 1 is a **Back** key. |
| Open a folder | Click the folder in the sidebar, or in the sheet **Profiles & Folders**. Or push a key whose action is **Open a folder**. |
| Go back | Push the **Back** key. Or click the page name in the toolbar. |
| Open a folder that is inside the open folder | Push a key whose action is **Open a folder**, or click that folder in the sidebar. The toolbar shows each open folder. |
| Rename, copy, move, or remove a folder | Use the card of the folder. Or right-click the folder in the sidebar, as you do for a page. **Remove…** asks for a confirmation. You can undo the removal. |

While a folder is open, the toolbar shows the page, and then each open
folder, in place of the pages. Click the page name to close every folder.
Click a folder name to show that folder.

**Next page** and **Previous page** close every folder. They go to the next
or the previous page. They do not open a folder. A different profile also
closes every folder. In the menu bar item, a click on the page that the
device shows also closes every folder.

**Copy to All Pages** is dim while a folder is open.

A folder has no background of its own. The line of help tells you that the
knobs, the touch bar, and the background are those of the page. If the folder
has no **Back** key, it also tells you that **Next page** or a different
profile closes it.

### Right-click menus

Right-click a thing to get its menu. The menu has only the commands that
the thing can do now.

| Right-click this | The menu has |
|---|---|
| A key, a bar panel, or a knob | **Choose Action…**, or **Edit Action…**, **Change Action…**, and **Test Action**. Then the icon, the image, and the appearance, if the control has a display. For a knob with a light: **Light Colour…**. Then **Copy**, **Paste**, **Copy to All Pages**, **Remove Action**, and **Clear**. |
| A key that opens a folder | The same, and **Open Folder** |
| The groove below the knobs, the display between the keys, or the window beside the device | The menu of the page or the folder that the window shows |
| The body of the device | **Device Settings…**, **Brightness**, and **Profile Settings…** |
| A page in the toolbar or in the sidebar | The name, the order, and the copy of the page, **Add a Page**, **Add a Folder**, and the removal. The active page also has its background. |
| A folder or a profile in the toolbar or in the sidebar | The name, the copy, the settings, and the removal |

The action commands are for the gesture that the action card shows.

### The cards of the page

To see the cards of the active page, click the groove below the knobs, or an
empty part of the window beside the device.

| Card | What it does |
|---|---|
| **Page 1 of 2** | The name of the page, its order, **Make first**, **Duplicate**, and **Remove…**. An arrow is dim on the first or the last page. **Remove…** is dim when the profile has one page only. |
| **Background** | The background of the page. See [The background of a page](#the-background-of-a-page). |
| **Touch bar · Action** | The actions of **Swipe L** and **Swipe R** on this page. See [The touch bar](#the-touch-bar). |

While a folder is open, the first card shows the folder.

⌘Z undoes each of these changes. One edit of the name is one step.

![The cards of the page](images/page.jpg)

### The background of a page

Each page can have a background. The device shows it on its full display,
800 × 480 pixels, behind the key faces and the bar panels. The window shows
the same background behind the controls in the device picture.

A key face or a bar panel with no fill shows the part of the background at
its position, behind its title and its image. A fill covers the
background. To show the background on a key face, click the first colour on
its card **Appearance** ("No fill"). The automatic text colour is black or
white for the background behind the title.

To set the background, select the page (see
[The cards of the page](#the-cards-of-the-page)). Then use the card
**Background**:

| To do this | Do this |
|---|---|
| Use a colour | Click a colour. The last circle opens all colours, with a field for `#RRGGBB`. |
| Use an image | Click **Image…**, and select an image file |
| Remove the background | Click **Clear**. The display is black behind the controls. |

With an image, the card shows **Fill** and **Fit**. They tell how an image
that is not 800 × 480 goes on the display:

| Fit | Result |
|---|---|
| **Fill** (the default) | The image covers all of the display. The parts of the image out of the display do not show. |
| **Fit** | All of the image shows. Black fills the rest of the display. |

OpenCraft keeps a copy of the image in the profile. Thus you can move or
delete the original file. A copy of the page, the export of the profile, and
⌘Z include the background.

## Profiles

A profile is a named set of pages. You can use one profile for each type of
work, for example one for video calls and one for photos. The device shows
the active profile.

The sheet **Profiles & Folders** shows all profiles. To open it, click the
name of the active profile in the toolbar. The active profile has a green row
and a check mark. The line below the profiles tells why that profile is
active: "Selected", "Because “*application*” is in front", or "The default
profile: the front application has no linked profile".

![The sheet Profiles & Folders](images/profiles.jpg)

The sidebar shows the same profiles below **PROFILES**. The active profile has
the mark **ON DEVICE**, and its pages are below it. Point at **ON DEVICE** to
see why that profile is active.

A profile that is not active can show two marks in the sidebar:

- The name of the first application that changes to this profile, and
  "+*N*" when more applications do the same.
- **DEFAULT**, when this profile is the default profile.

If the two marks apply, the row shows both.

| To do this | Do this |
|---|---|
| Select a different profile | Click the name of the profile in the sheet or in the sidebar |
| Add an empty profile | Click **New profile** in the sheet. Or click **+** at the right of **PROFILES** in the sidebar, then **New Profile**. Type a name, and push Return. |
| Add a profile from a file | Click **Import profile…** in the sheet. Or click **+** in the sidebar, then **Import a Profile…**. Select the file, and click **Import**. |
| Add a ready profile | Click **Ready profiles…** in the sheet, and then **Add**. Or click **+** in the sidebar, then **Ready Profiles**, then the application. OpenCraft adds that profile and makes it the active profile. |
| Copy a profile | Click **Duplicate** in the settings of the profile. Or right-click the profile in the sidebar, and select **Duplicate**. The copy has the name "*name* copy". |
| Give a profile a different name | Change the name in the settings of the profile. Or double-click the profile in the sidebar. Type the name, and push Return. |
| Remove a profile | Click **Remove the profile…** in the settings of the profile. Or right-click the profile in the sidebar, and select **Remove**. Then click **Remove**. You cannot remove the last profile. |

- A new profile or a copy becomes the active profile.
- A double-click on a profile that is not active also makes it the active
  profile.
- OpenCraft does not delete a removed profile. It moves the profile to the
  folder `removed` in the profiles folder. To get it back, see
  [The files of OpenCraft](background.md#the-files-of-opencraft).
- To change the profile from the device, set the action "Select a profile"
  on a control. See [Select a profile](actions.md#select-a-profile).

The ready profiles are for Safari, Finder, Zoom, Keynote, Xcode,
and Final Cut Pro. Each profile links to its application. The keys and the
knobs are the same as at the first start. See
[Ready profiles](install.md#ready-profiles).

If a profile on this computer already links to that application, that
profile keeps the link. The new profile still has its keys. The window
shows "*application* stays linked to *profile*."

### Profile settings

Click **⋯** beside the profile in the sheet **Profiles & Folders**. Or
right-click a profile in the sidebar, and select **Profile Settings…**. For
the active profile, you can also push ⌃⌘P, or push ⌘K and type "profile
settings". Escape closes the sheet.

![The settings of the profile "Everyday Mac"](images/profile-settings.jpg)

| Setting | What it does |
|---|---|
| **Name** | The name of the profile. The new name applies when you push Return, click **Done**, or click a different control. An empty name does not change the name. |
| **Colour** | The colour of the profile icon. The first circle removes the colour. **Other…** opens all colours. |
| **First page** | The page that the device shows when the profile becomes the active profile, also when OpenCraft starts. If you remove this page, the first page in the list is the first page again. |
| **Default title style** | The font, the size, the weight of the font, the position, and the colour of a title that has no own style. A key with no own title style follows these values. **Reset** makes each part the engine default again. |

**Default title style** has the rows **Font**, **Position**, and
**Colour**. The row **Font** also has the size, **B**, **I**, and **U**.

- **Font** opens the list of the installed fonts. The first one is the
  system font.
- **Position** has **Automatic**, **Top**, **Middle**, **Bottom**, and
  **None**. **Automatic** puts the title at the middle of a key with no
  image or icon, and at the bottom of a key with an image or an icon.
- **Colour** opens the colours. The automatic colour is black or white for
  the fill.
- **Reset** makes each part the engine
  default: the system font, the automatic position, 20 pt, the automatic
  colour, bold, upright, and no underline.

A key with no own title style follows these values at once. A part that the
key has as its own value does not change.

### Applications

The section **Applications** of the profile settings lists the applications
that use this profile.

| To do this | Do this |
|---|---|
| Add an application | Click **Add an application…**. Select the application in the list, or click **Choose a different application…** and select its file. |
| Remove an application | Click **Remove** at the right of its name |

- One application uses one profile. If you add an application that another
  profile already has, the link moves to this profile. Before you add it,
  the list shows "Linked to “*profile*”" at the right of that application.
- A profile can have 32 applications.
- A line "Linked to “*profile*”. That link applies." means a profile above
  this one in the list also has that application. That profile keeps the
  link. To move the link to this profile, click **Add an application…** and
  select the same application.
- The device does not change at the moment you add a link. It changes the
  next time you go to that application. See
  [The profile follows the front application](#the-profile-follows-the-front-application).

**Default profile** is a switch at the bottom of the section. The help text
is "The device shows this profile when the front application has no linked
profile." The switch of the default profile is on, and you cannot turn it
off. To move the mark, open a different profile and turn **Default profile**
on. A new profile, a copy, and an imported profile do not get the mark from
the file. A new profile does not take the mark from the profile that has it.
With no mark, OpenCraft uses the first profile that has no link, in the order
of the identities. While each profile has a link, OpenCraft uses the first
profile. A new profile with no link is then the default profile.

- Each change applies at once. Edit > Undo can undo a change of the first
  page of the active profile. It cannot undo a change of the name, of the
  colour, of an application link, or of the default profile.
- Click **Done**, or push Return or Escape, to close the sheet.
- **Remove the profile…** asks for a confirmation, and then removes the
  profile.

### Export and import a profile

You can put a profile in one file, for example to keep a copy or to give
the profile to a different person. The file has the extension `.opencraft`.
It contains the pages with their icons, the images, the colour, the first
page, and the application links of the profile. It does not contain the
default-profile mark. That mark stays on this computer.

| To do this | Do this |
|---|---|
| Put a profile in a file | Open its settings, and click **Export as a file…**. Or right-click the profile in the sidebar, and select **Export…**. Select a folder and a name, and click **Save**. The status line shows the name of the file. |
| Add a profile from a file | Click **Import profile…** in the sheet **Profiles & Folders**. Select the file, and click **Import**. Or push ⌘K, type "Import a profile", and push Return. |

- An import adds a new profile and makes it the active profile. The device
  then shows its first page.
- If a profile has the same name, the new profile gets a number after its
  name, for example "Work 2".
- The file contains the settings of each action. OpenCraft writes `~` in
  place of your home folder in each path. A command and each other setting
  stay as they are. Look at your actions before you give the file to a
  different person. An imported path that starts with `~/` uses the home
  folder of that Mac.
- OpenCraft imports only a profile for the model of your device.
- If the file links an application that a profile on this computer already
  has, the profile on this computer keeps the link. The window shows
  "*application* stays linked to *profile*."
- OpenCraft checks a file before it uses it. A file that is not a profile
  file, that is too large, or that has an error gives a message, and
  OpenCraft adds no profile. See
  [Messages in the window](faults.md#messages-in-the-window).

## The profile follows the front application

OpenCraft changes the profile when you go to an application that needs a
different profile. A profile that you select with a key or the menu bar
item stays until then. A profile that you select in the OpenCraft window
stays while OpenCraft is in front, so that you can edit it. When you go
back to an application, its profile comes back.

| You do this | The device shows |
|---|---|
| You go to an application that a profile lists | That profile |
| You go to an application that no profile lists | The default profile |
| You select a profile with a key or the menu bar item, and then you go to an application that has the same result | The profile that you selected |
| You open OpenCraft, select a different profile, and then go back to the application | The profile of that application |
| You turn the setting off | The profile that is active now, until you select a different profile |
| The screen locks, or the computer sleeps | No change. After the unlock or the wake, the next application applies the rule. |

The setting is on until you turn it off. OpenCraft keeps your setting
after a restart. To turn it off, open
[the tab General](background.md#the-tab-general) and turn off **Change the
profile with the front application**. The switch **Auto-switch with active
app** in the sheet **Profiles & Folders** and the menu bar item **Follow the
Front Application** do the same. The check mark shows when the setting is on.

With the setting on and no application in any profile, the profile does not
change by itself. OpenCraft changes it only when an application needs a
different profile.

## Device settings

The device settings are for the device, not for a profile. A change of the
profile or of the page does not change them.

1. Select the device. Click **Connected** (or **Not connected**) in the
   toolbar, or the device at the top of the sidebar, or the body of the device
   in the device picture. The device picture gets a green outline.
2. Change a setting on the cards. To change a brightness, drag its slider. The
   number at the right shows the value. The device shows the change at once.
3. To go back to the settings of a control, click a control in the device
   picture.

![The device settings](images/device-settings.jpg)

The card **Device** shows the model and the firmware version. It shows "Not
available" when no device is connected or the version cannot be read. No
serial number is shown.

The arrows at the right of the device in the sidebar open the list of the
devices. OpenCraft operates one device at a time, thus the list has one
device.

| Card | Setting | Values | Default |
|---|---|---|---|
| Brightness · Screen off after | Brightness | 15 to 100 percent. The device gives the same light for all values from 0 to 15, thus the lowest value is 15. | 80 percent |
| Brightness · Screen off after | Screen off after | Never, 1, 5, 10, 15, 30 or 60 minutes with no device input | Never |
| Device | Haptic feedback | On or off. The device vibrates a little when you operate a control. | On |
| Knob lights | Mode | **Effect**: the colours of the device change slowly. **Colours**: one colour for each knob. **Off**: no light. | Effect |
| Knob lights | Light | 1 to 100 percent. In the mode **Off**, the slider does not show, and its value stays. | 100 percent |

**Screen off after** measures input on the device, not input on the
computer. At the chosen time, the device goes dark as with the **Screen off**
action. The saved brightness stays. Select **Never** to stop the timer.
Changing the timer does not wake a device that is already dark. To wake it,
select **Wake Device** in the menu bar item or open the OpenCraft window.
A device key also wakes it. The first press starts no action. See
[Screen off](actions.md#screen-off).

To give one knob light a colour, see [The light of a knob](#the-light-of-a-knob).
To give each knob light a colour here:

1. On the card **Knob lights**, click **Colours**.
2. Click the circle of a knob. The first circle is knob 1.
3. Click a colour. Or type a colour in the form `#RRGGBB`, for example
   `#FF8000`, and push Return. The colours close.

A black knob light is off. If all knob lights are black, all knob lights are
off.

You can change the device settings when no device is connected. OpenCraft
sends them to the device when you connect it.
