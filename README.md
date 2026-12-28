# zmk-module-virtual-touchpad

Prototype. Turns trackball motion into virtual fingers on a Windows Precision
Touchpad, so that Windows does the scrolling, smooth and with inertia, the
zooming and the three- and four-finger gestures. The cursor stays a normal
mouse. USB only.

While `&vtp VTP_SCROLL` is held, two fingers follow the ball. They touch down
when the ball starts to move and are lifted when the key is released. At the
edge of the pad they are lifted and put back at the opposite side.

The fingers are also lifted, with the key still held, when a fast ball starts to
slow down, so that Windows continues the scroll by inertia. They touch down
again, which stops the inertia, when the ball is moved again. A ball that merely
stops does not end the inertia. Set `coast-ms` to end it
after a fixed time.

While `&vtp VTP_ZOOM` is held, two fingers move apart when the ball rolls up and
together when it rolls down. Sideways motion is ignored. Equal motion zooms by
equal factors; `zoom-counts` sets how much motion doubles the distance, and
`invert-zoom` swaps the directions. There is no inertia. When the fingers cannot
move any further, they rest, are lifted and put back.

While `&vtp VTP_3F` or `&vtp VTP_4F` is held, three or four fingers swipe. They
move like two scrolling fingers, including `invert-x` and `invert-y`: when a fast
ball slows down, or at the edge of the pad, they are lifted, which completes the
swipe. The next push is another swipe, with the key still held.
`swipe-scale-y-percent` makes vertical swipes more or less sensitive. Pressing the key
for up to 200 ms without moving the ball taps with three or four fingers.

After the release, motion is dropped until the ball comes to rest, so that the
cursor does not interrupt inertial scrolling.

If the host has not enabled touchpad reporting, or USB is not the selected
output, motion passes through to the next input processor.

## Usage

Enable one more USB HID instance than already in use:

```conf
CONFIG_USB_HID_DEVICE_COUNT=2
CONFIG_HID_INTERRUPT_EP_MPS=64
```

```dts
#include <behaviors/virtual_touchpad.dtsi>

/ {
    virtual_touchpad: virtual_touchpad_processor {
        compatible = "ihiroky,input-processor-virtual-touchpad";
        #input-processor-cells = <0>;
        hid-index = <1>;
        invert-x;
        invert-y;
    };
};

&trackball_listener {
    input-processors = <&virtual_touchpad /* ... */>;
};
```

Put it first, so that it gets the raw motion. The properties for scale, zoom, pad
size and tap avoidance are described in the
[binding](dts/bindings/input_processors/ihiroky,input-processor-virtual-touchpad.yaml).

The device is not certified by Microsoft and reports the default
certification status.

## Tests

`tests/run.sh` tests the gesture logic with the host compiler.
`tests/run.sh descriptor` prints the report descriptor.

`tests/emulate.py` creates the touchpad on Linux through `/dev/uhid`, without a
keyboard, and checks how the kernel and libinput read it. It covers neither the
USB code of the firmware nor Windows' own behavior. With `--visible` the desktop
sees the gestures as well. A text argument selects scenarios by name,
for example `tests/emulate.py --visible zoom`.

## Trial build for Rokibo

Uses the workspace in `../zmk-config-rokibo_rev2/.zmk/dya-studio` and the
configuration in `../zmk-config-rokibo_rev2-touchpad`. Run it here; the UF2
files go to `build/rokibo/firmware/`.

```sh
P="$(dirname "$PWD")"
docker run --rm --user "$(id -u):$(id -g)" \
  -e XDG_CACHE_HOME=/tmp/zephyr-cache -v "$P:$P" \
  zmkfirmware/zmk-build-arm:4.1@sha256:edb1c953438c6f720ddb79c3762f3972013b7fbbaf4fff3592fc869983e7afc5 \
  python3 "$PWD/scripts/build-rokibo.py" rokibo_rev2-dongle rokibo_rev2-dongle-plus-ips
```
