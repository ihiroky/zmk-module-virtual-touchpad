# zmk-module-virtual-touchpad

A ZMK module that turns trackball motion into virtual fingers on a touchpad.
While a key is held, the ball scrolls smoothly and with inertia, zooms, or swipes
with three or four fingers. The module only sends the finger motion; what a
gesture does is up to the host. The cursor stays a normal mouse.

To the host, the keyboard also is a touchpad that follows the Windows Precision
Touchpad specification, which Linux supports as well. So far it has only been
used on Linux; Windows is untested.

It works over USB only, not over Bluetooth. A wireless keyboard needs a USB
dongle that runs the keymap, or a cable to its central.

## Status

Prototype.

| Host | State |
|---|---|
| Linux | Scrolling, pinch zoom and swipes work with a real keyboard on GNOME. Taps are only checked with the emulator (see [Tests](#tests)). |
| Windows | **Not tested yet.** |
| Others | Not tested |

The device is not certified by Microsoft and reports the default
certification status.

## Requirements

- **USB.** The part that runs the keymap has to be connected to the host by USB,
  and USB has to be the selected output (`&out OUT_USB`). Over Bluetooth the
  touchpad does not exist. While USB is not in use, or the host has not enabled
  touchpad reporting, motion passes through to the next input processor.
- **A pointing device** that already moves the cursor through a
  `zmk,input-listener`. It has to report relative motion (`INPUT_REL_X`,
  `INPUT_REL_Y`), with positive values to the right and down.
- **ZMK on Zephyr 4.1** with the USB device stack that provides `usb_hid`. Built
  and used with [cormoran/zmk](https://github.com/cormoran/zmk) `main+dya`. The
  module also builds with the official
  [zmkfirmware/zmk](https://github.com/zmkfirmware/zmk) `main`, but this has not
  been tried on hardware.
- **A free USB HID instance and IN endpoint.** The touchpad is a HID interface of
  its own, next to ZMK's keyboard and mouse.
- On a split keyboard, the module runs on the central. The sensor may be on a
  peripheral. The halves do not need to be flashed again for it.

## Installation

### 1. Add the module

In `config/west.yml`, next to the entries you already have:

```yaml
manifest:
  remotes:
    - name: ihiroky
      url-base: https://github.com/ihiroky
  projects:
    - name: zmk-module-virtual-touchpad
      remote: ihiroky
      revision: main # better: a commit hash
```

For a local build, `-DZMK_EXTRA_MODULES=/path/to/zmk-module-virtual-touchpad`
does the same.

### 2. Configure USB

In the `.conf` of the keyboard, or of the central:

```conf
CONFIG_ZMK_USB=y
CONFIG_ZMK_POINTING=y
# One more than without the touchpad. The default is 1.
CONFIG_USB_HID_DEVICE_COUNT=2
# The touchpad report has 30 bytes; the default of 16 is too small.
CONFIG_HID_INTERRUPT_EP_MPS=64
```

If another module has its own HID interface, for example for battery levels,
count it as well.

### 3. Add the input processor

In the devicetree overlay of the keyboard, or of the central:

```dts
/ {
    virtual_touchpad: virtual_touchpad_processor {
        compatible = "ihiroky,input-processor-virtual-touchpad";
        #input-processor-cells = <0>;
        hid-index = <1>; // the last instance: CONFIG_USB_HID_DEVICE_COUNT - 1
        invert-x;
        invert-y;
    };
};

&trackball_listener {
    input-processors = <&virtual_touchpad /* the ones you already have */>;
};
```

`trackball_listener` stands for the label of your `zmk,input-listener`.

- Define exactly one node, and only for a build with USB and pointing enabled.
- Put it **first**, so that it gets the raw motion.
- Put it into the listener itself, **not into a layer override** (a child node
  with `layers`). ZMK ignores there that the motion was used up, so the cursor
  would move as well.
- If a layer override is active while the key is held, it runs before the
  listener's own processors. Without `process-next` it takes all of the motion,
  and the touchpad gets none. Remove the override from the layer of the keys.

### 4. Assign the keys

In the keymap:

```dts
#include <behaviors/virtual_touchpad.dtsi>

/ {
    keymap {
        compatible = "zmk,keymap";

        gesture_layer {
            bindings = <&vtp VTP_SCROLL  &vtp VTP_ZOOM  &vtp VTP_3F  &vtp VTP_4F>;
        };
    };
};
```

Use the bindings as plain keys, on any layer. Behind a hold-tap, the hold only
starts after its tapping term, and a tap of `VTP_3F` or `VTP_4F` is hard to do.

With ZMK Studio, "Virtual Touchpad" can be assigned there, too. A keymap saved
by Studio wins over the one in the firmware; if the keys do nothing after
flashing, assign them in Studio.

**Shared keymaps.** The include also has to resolve in the builds of the
peripherals, so the module must be available to all of them. `&vtp` does nothing
in a build without the input processor. If the listener is configured in the
shared keymap as well, define a macro in the overlay that has the node:

```dts
// Overlay of the central
#define MY_VIRTUAL_TOUCHPAD &virtual_touchpad

// Keymap
#ifndef MY_VIRTUAL_TOUCHPAD
#define MY_VIRTUAL_TOUCHPAD
#endif

&trackball_listener {
    input-processors = <MY_VIRTUAL_TOUCHPAD /* ... */>;
};
```

### 5. Set up the host

**Linux.** The kernel's `hid-multitouch` driver and libinput pick it up without
configuration. In the touchpad settings of the desktop:

- Keep the touchpad enabled while a mouse is connected. The keyboard itself is
  also a mouse.
- Turn on natural scrolling if you use `invert-x` and `invert-y`.
- Turn on tap-to-click for three-finger taps, which become a middle click.

What a swipe does depends on the desktop. GNOME Shell 50 treats three and four
fingers alike: sideways switches workspaces, up and down opens and closes the
overview.

**Windows** (untested). In Settings, under Bluetooth & devices > Touchpad:

- The page has to be there. If it is not, remove the old device in the Device
  Manager and plug the keyboard in again.
- Turn on "Leave touchpad on when a mouse is connected".
- The actions of three- and four-finger gestures are chosen on the same page.

### 6. Check it

On Linux, `sudo libinput list-devices` shows a device whose name ends in
"Touchpad". `sudo libinput debug-events --enable-tap` prints
`POINTER_SCROLL_FINGER`, `GESTURE_PINCH_*` and `GESTURE_SWIPE_*` while you use the
keys. Four-finger taps are not shown there; `sudo evtest` shows them as
`BTN_TOOL_QUADTAP`.

| Problem | Cause |
|---|---|
| Build: "Raise CONFIG_USB_HID_DEVICE_COUNT" | `hid-index` must be less than the count, and not 0 |
| Build: "Set CONFIG_HID_INTERRUPT_EP_MPS=64" | Missing in the `.conf` of this build |
| Build: undefined reference to `__device_dts_ord_...` | The node exists in a build without USB or pointing, or on a peripheral |
| No touchpad on the host | `hid-index` is shared with another module, or the host still remembers the old device: plug it in again |
| The cursor moves while the key is held | USB is not the selected output, the host has not enabled the touchpad, or the processor is in a layer override |
| Neither the cursor nor a gesture moves | The touchpad is turned off on the host, for example because a mouse is connected |
| Gestures go the wrong way | `invert-x`, `invert-y`, `invert-zoom`, or natural scrolling on the host |

## Keys

| Binding | While held |
|---|---|
| `&vtp VTP_SCROLL` | Two fingers follow the ball and scroll |
| `&vtp VTP_ZOOM` | Two fingers move apart when the ball rolls up, and together when it rolls down |
| `&vtp VTP_3F` | Three fingers swipe; a short press without motion taps |
| `&vtp VTP_4F` | Four fingers swipe; a short press without motion taps |

**Scrolling.** The fingers touch down when the ball starts to move and are lifted
when the key is released. At the edge of the pad they are lifted and put back at
the opposite side. They are also lifted, with the key still held, when a fast
ball starts to slow down, so that the host continues by inertia. Moving the ball
again, or pressing the key again, stops the inertia. A ball that merely stops
does not.

**Zooming.** Sideways motion is ignored, and equal motion zooms by equal factors.
There is no inertia. When the fingers cannot move any further, they rest, are
lifted and put back.

**Swiping.** The fingers move like for scrolling, but one push of the ball is one
swipe: lifting them completes it. The next push is another swipe, with the key
still held. Motion that goes on after the fingers reached the edge, or after a
fast ball slowed down, can start another swipe, too.

**Tapping.** Releasing `VTP_3F` or `VTP_4F` within 200 ms, without having moved
the ball, taps for about 50 ms. A longer press without motion does nothing.

After the release of any key, motion is dropped until the ball comes to rest, so
that the cursor does not interrupt inertial scrolling.

### 5. Change the parameters at runtime (optional)

With this, [DYA Studio](https://studio.dya.cormoran.works) can change all
[parameters](#parameters) but `hid-index`, `width` and `height` without a new
firmware. It needs a ZMK with the custom Studio RPC protocol, such as
[cormoran/zmk](https://github.com/cormoran/zmk) `main+dya`, and
[zmk-feature-custom-settings](https://github.com/cormoran/zmk-feature-custom-settings)
in `config/west.yml`:

```yaml
    - name: zmk-feature-custom-settings
      remote: cormoran # url-base: https://github.com/cormoran
      revision: main # better: a commit hash
```

In the `.conf` of the keyboard, or of the central, in addition to what
[ZMK Studio](https://zmk.dev/docs/features/studio) needs:

```conf
CONFIG_ZMK_STUDIO=y
CONFIG_ZMK_CUSTOM_SETTINGS=y
CONFIG_ZMK_CUSTOM_SETTINGS_STUDIO_RPC=y
CONFIG_ZMK_VIRTUAL_TOUCHPAD_STUDIO_RPC=y
CONFIG_ZMK_STUDIO_RPC_RX_BUF_SIZE=128
CONFIG_ZMK_LOW_PRIORITY_THREAD_STACK_SIZE=2048
```

DYA Studio lists the parameters in the advanced settings of its settings page,
under `ihiroky__virtual_touchpad`. Their names have underscores there, for
example `scroll_scale_percent`.

- A change works from the next key press on, but is lost at the next start unless it is saved.
  Discarding returns to the saved values, resetting to the ones in the
  devicetree.
- A saved value wins over the devicetree, also after flashing a firmware with
  another one. Reset the parameter to use the new value.
- Reading works while Studio is locked. Changing needs `&studio_unlock`.
- The values are stored on the part that runs the keymap. A dongle and a central
  half have their own.

Other clients can read all parameters, and change several at once, with the
messages in [virtual_touchpad.proto](proto/ihiroky/virtual_touchpad/virtual_touchpad.proto).
`Apply` stores all given values or none of them.

## Parameters

Properties of the input processor. Only `hid-index` is required. The build fails
if a value is outside the range given here. Ranges marked with * only apply if the
parameters can be [changed at runtime](#5-change-the-parameters-at-runtime-optional).

Finger travel is in units of 0.01 mm on the virtual pad. With the default
`scroll-scale-percent` and `swipe-scale-percent` of 400, one sensor count moves the fingers by 0.04 mm.

### Device

| Property | Default | Range | Meaning |
|---|---|---|---|
| `hid-index` | (required) | 1 to `CONFIG_USB_HID_DEVICE_COUNT` - 1 | USB HID instance to use, for example 2 for `HID_2`. 0 is ZMK's keyboard. |
| `width` | 10160 | 6400 to 32767 | Reported width of the pad, in 0.01 mm |
| `height` | 6985 | 3200 to 32767 | Reported height of the pad, in 0.01 mm |

A larger pad lets one push go further before the fingers reach the edge. The
minimum is what Windows requires; whether it accepts a pad much larger than a
real one is not known yet.

### Sensitivity and direction

| Property | Default | Range | Applies to | Meaning |
|---|---|---|---|---|
| `scroll-scale-percent` | 400 | 1 to 10000 | Scroll | Finger travel per sensor count, in percent of 0.01 mm. More is faster. |
| `swipe-scale-percent` | 400 | 1 to 10000 | Swipe | The same for three- and four-finger swipes. Independent of `scroll-scale-percent`. |
| `zoom-counts` | 1200 | 50 to 20000 | Zoom | Sensor counts that double or halve the distance of the fingers. **Less** is faster. |
| `invert-x` | off | | Scroll, swipe | Move the fingers left when the ball rolls right |
| `invert-y` | off | | Scroll, swipe | Move the fingers up when the ball rolls down |
| `invert-zoom` | off | | Zoom | Zoom in when the ball rolls down instead of up |

With `invert-y`, and "natural" scrolling on the host, rolling the ball down
scrolls down. Swipes are inverted as well: rolling the ball up is a swipe down.

### Touching down and lifting

| Property | Default | Range | Applies to | Meaning |
|---|---|---|---|---|
| `start-threshold` | 8 | 0 to 10000 * | Scroll, swipe | Finger travel needed before the fingers touch down, in 0.01 mm. Swipes need at least 100, so that a wobble does not prevent a tap. |
| `min-contact-ms` | 350 | 0 to 10000 * | All but taps | A touch that hardly moved is held at least this long, so that the host does not take it for a tap (a right click with two fingers) |
| `settle-ms` | 80 | 0 to 10000 * | All | After the release, motion is dropped until the ball has rested this long |
| `settle-max-ms` | 1000 | 0 to 60000 * | All | Motion is dropped for at most this long after the release |

### Inertia

These also decide when a swipe is completed with the key still held.

| Property | Default | Range | Meaning |
|---|---|---|---|
| `coast-speed` | 70 | 0 to 2000 | The fingers must have moved at least this fast, in mm/s, to be lifted when the ball slows down. With 0 they stay down until the release or the edge. |
| `coast-drop-percent` | 80 | 0 to 100 * | The ball counts as slowing down below this part of its top speed |
| `coast-boost-percent` | 100 | 0 to 1000 * | Speed of the fingers at the lift, in percent of the ball's top speed. More gives longer inertia. |
| `coast-stop` | 100 | 0 to 10000 * | Finger travel within about 0.1 s that counts as moving the ball again, in 0.01 mm. Less is taken for wobble of the resting ball. |
| `coast-ms` | 0 | 0 to 60000 * | Ends inertial scrolling after this time, for example 900. With 0 the host decides. Scrolling only. |
| `inertia-ms` | 3000 | 0 to 60000 * | How long the host is assumed to scroll by inertia. Pressing the scroll or zoom key within this time after a lift stops it. |

### Tuning

| Problem | Change |
|---|---|
| Scrolling is too slow or too fast | `scroll-scale-percent` |
| Swiping is too slow or too fast | `swipe-scale-percent` |
| Zooming is too slow | Lower `zoom-counts` |
| The fingers reach the edge too often | Raise `width` and `height`, or lower `scroll-scale-percent` or `swipe-scale-percent` |
| Inertia does not start | Lower `coast-speed`, or raise `coast-drop-percent` |
| Inertia is too short | Raise `coast-boost-percent` |
| Inertia goes on for too long | Set `coast-ms` |
| Inertia stops by itself | Raise `coast-stop` |
| The cursor jumps after the release | Raise `settle-ms` |
| Short touches right-click | Raise `min-contact-ms` |

As an example, the trackball of the
[Rokibo](https://github.com/ihiroky/zmk-config-rokibo_rev2), the split keyboard
this module was developed on, uses `width = <20000>`,
`height = <16000>`, `zoom-counts = <400>`, `swipe-scale-percent = <800>`,
`invert-x` and `invert-y`.

### Kconfig

| Option | Default | Meaning |
|---|---|---|
| `CONFIG_ZMK_VIRTUAL_TOUCHPAD` | y with the input processor in the devicetree | Enables the module. Needs `CONFIG_ZMK_USB` and `CONFIG_ZMK_POINTING`, and the central of a split keyboard. |
| `CONFIG_ZMK_VIRTUAL_TOUCHPAD_STUDIO_RPC` | n | Allows to [change the parameters at runtime](#5-change-the-parameters-at-runtime-optional). Needs `CONFIG_ZMK_CUSTOM_SETTINGS_STUDIO_RPC`. |
| `CONFIG_ZMK_VIRTUAL_TOUCHPAD_STACK_SIZE` | 1024 | Stack size of its work queue |
| `CONFIG_ZMK_VIRTUAL_TOUCHPAD_THREAD_PRIORITY` | 5 | Priority of its work queue |
| `CONFIG_ZMK_VIRTUAL_TOUCHPAD_LOG_LEVEL_DBG` | n | Logs the changes of the gesture state |

## Tests

`tests/run.sh` tests the gesture logic with the host compiler.
`tests/run.sh descriptor` prints the report descriptor.

`tests/build-firmware.sh` builds a minimal firmware, configured in
`tests/firmware`, against a given ZMK repository and revision. It needs the build
environment of ZMK, for example its container image:

```sh
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD:/module" -w /module \
    zmkfirmware/zmk-build-arm:4.1 tests/build-firmware.sh zmkfirmware/zmk main
```

With `studio` as a third argument, and `cormoran/zmk` `main+dya`, the parameters
can be changed at runtime. This also runs `tests/studio`, which changes, saves
and resets them in a firmware for the build host, also with a store that fails.

Without a container, set `WORKSPACE` to a directory outside if the module is
itself part of a west workspace.

GitHub Actions runs both for every pull request and every push to `main`, the
build with `cormoran/zmk` `main+dya`, with and without `studio`, and with the
official `main`. The build does not show that the firmware works on a keyboard.

`tests/emulate.py` creates the touchpad on Linux through `/dev/uhid`, without a
keyboard, and checks how the kernel and libinput read it. It covers neither the
USB code of the firmware nor Windows' own behavior. With `--visible` the desktop
sees the gestures as well. A text argument selects scenarios by name,
for example `tests/emulate.py --visible zoom`. It is not part of the CI.
