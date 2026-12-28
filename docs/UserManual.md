<img align="right" src="img/menu_app_list.png" width="32%">

# α7 hacks - user manual

## Installation
You'll need tools from the [PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE/) project to install this app. See the [Usage chapter in their readme](https://github.com/ma1co/Sony-PMCA-RE#usage).

After installation, you can find the app in the apps tab, "Application List", "α7 hacks". Start it once by hand, it should then start automatically in the background.


## Main screen
<img align="right" src="img/app_main.png" width="32%">

This shows a list of all configured lenses, with the currently selected one highlighted, and it shows a log.

## [🔧] Settings
The settings screen let's you enable and disable and configure the patches.

Use `Wheel1` to quickly scroll trough the settings, and use `Wheel2` to quickly change dropdowns and sliders, and `C1` to jump to Save/Apply.

### 24-hour clock
Normally, the camera decides if you want a 12- or 24-hour time notation based on your selected date notation. This option forces 24-hour notation.

### Vintage lens improvements
<img align="right" src="img/app_settings.png" width="32%">

This setting makes the camera work better with non-electronic lenses. It does many things.

- Renames the "SteadyS. Focal Len." setting to "Manual Focal Length".
- Reads the current focal length from that setting
- In (semi-)automatic modes with Auto ISO enabled, it lets the camera pick a minimum shutter speed based on the focal length instead of sticking to 1/60.
- It matches a lens from `a7hacks.ini` and makes the camera write that to EXIF. (see "Configuration and lenses" down below)

It is strongly recommended to bind a custom button to the "Manual Focal Length" setting, via the main menu, **[⚙️]** tab, 6th page, "Custom Key Settings".

### Histogram on Level display
Adds a histogram to the Level display.

It is required to then enable the Level display for the Monitor (LCD) or Finder (EVF) with the settings in the main menu, **[⚙️]** tab, 2nd page.

It it then recommended to disable the Histogram display, since it is now redundant. 

### On Screen Display enhancements
Adds an always-on clock, and a toast with our IP Address(es) when WiFi connects.

This feature may be extended, suggestions are welcome!

### Shutdown Screen
Searched the SD card for a `shutdown.gif` or `shutdown.png` (which must be 640x480 pixels) and shows this image for a set amount of time when you switch off the camera. Animated GIFs are supported.

### Filesystem driver fixes
By default, the camera does not allow filenames longer than 8.3, and cannot open files that aren't fully uppercase, and it handles timezones incorrectly. This setting fixes those.

### Custom NFC tag
This setting programs the NFC tag on the side of the camera to any custom content, for example an URL to your own website.

### Comic font
The largest and sillyest patch of them all. This replaces the UI font with Comic Relief, a clone of Comic Sans with an open license.

### Custom focus peaking color
Replaces one of thee three focus peaking colors with the name "Custom", and lets us select any color in its place with a color picker, or based on the UI's accent color.

### Accent color
Replaces the orange accent color across the entire UI.

The preview has tree segments:
- the top-center area is the main accent color.
- the bottom-left is the color used for warnings. Usually red, unless the main color is too close to red/orange, then it's equal to the main color.
- the bottom-right color is used by the level tool. Usually the main color, unless it's too close to green.

### SSH/SFTP server
Allows you to enable an SSH server with STFP enabled. You can set both the shell and sftp to read-only modes or disable them separately.

This will also make sure wifi is connected to a network whenever possible, use mDNS to make the camera discoverable, and use NTP to set the time when possible.

### Charge while on
By default, this camera will only charge on USB while it is switched off. This setting changes that, and lets you configure the current for connections to dedicated chargers and computers separately.

Be aware that not every USB port can supply more than 500 mA!

## [📃] Configuration and lenses
Most options can be controlled with the Settings panel in the app. But for full control and especially adding lenses, you can do that on a PC with any text editor.

Create a file `A7hacks.ini` with the following contents on the SD card root:
```
[config]
font = off                        # Univers → Comic Relief. For different fonts, see Generate.md
accentcolor = off                 # Any hue shift you'd like, or 'off'
time24 = on                       # 24h time notation regardless of selected date notation
manuallens = on                   # Features that make vintage/adapted lenses more usable
displevel = on                    # DISP mode Level also shows Histogram
peaking = accent                  # Custom Focus Peaking color in RRGGBB, or 'accent' to copy the accent color, or 'off'
filesystem = on                   # File names are case insensitive and preserving, file times are timezone aware
timezone = Europe/Amsterdam       # Automatically toggle DST for your timezone, in the form of 'Europe/Amsterdam'
nfc = https://example.com/        # Any URL you'd like the NFC tag to show. Could be any scheme including mailto: and tel:
osd = off                         # On Screen Display enhancements
shutdown = off                    # Shutdown screen, number of seconds or 'off'

[135]                             # Focal length of the lens, this has to be a value available in the menu
model = Yashica ML 135mm f/2.8    # Name of the lens as it should appear in the EXIF field LensModel
aperture = 2.8                    # Widest aperture of the lens, appears in the EXIF field MaxApertureValue

[ssh]
enabled = off                       # SSH/SFTP server over Wi-Fi, while airplane mode is off
sftp = ro                           # off, ro (nothing written) or rw
shell = off                         # root shell: off, ro (card and flash read-only) or rw
#key = ssh-ed25519 AAAA... you@pc   # a public key allowed in as root, one line per key

[charge_while_on]
enabled = on                      # off: USB as Sony made it (no charging while on)
current_charger = 1400            # charger or power bank: off, 500, 900 or 1400 (mA)
current_computer = 1400           # computer (USB mode as usual): off, 500, 900 or 1400
```

All settings are optional, the `[config]` settings default to the values in the example above. Values cannot contain `#` anywhere.

<img align="right" src="img/app_correct_lens.png" width="32%">

## [✏️] Correct lens
If you use the manual lens patches, and switch lenses often, you might occasionally forget to set the focal length for the new lens and then record the wrong lens info. So there is a correction tool in the app, to overwrite the lens info in recent photos with another lens from the ini file.

Use `Wheel1` to scroll quickly, and `Wheel2` to scroll and mark at the same time, to quickly select a group. Use `C3 🔍` to view a photo full-screen.

## [🌡️] Hardware Monitor
<img align="right" src="img/app_hwmonitor.png" width="42%">

This screen displays the uptime, some other stats and sensor values including temperatures.

## In case of emergency
It shouldn't happen, but if the camera ever freezes or keeps rebooting, you can try this:

1. Turn off the camera with the power switch.
2. Remove the battery, SD card, and any USB cable.
3. Turn on the camera without any SD card. The patcher should not run.
4. Optionally remove the app using `Menu -> Application List -> Application Management`.
