# In-car package

`dist/install` and `dist/uninstall` are two SD cards: copy the `mod` folder of one to the root of a
FAT32 card, then on the MMI: GEM -> M.I.B. -> Advanced Settings -> "Run Custom Script"
(older M.I.B.: "Run individual script"). The MMI restarts by itself after about 20 s.

Only for CarPlay mod pre-release 2026-12-26 (17:50). The card compares the installed files byte for byte and
stops without changing anything if they differ. Settings: `mod/babycam/new/babycam.env`.

Uninstall this first if you want to uninstall or update the CarPlay mod. (The other order is
also safe: the mod's own cards overwrite or delete the two shared files, ours are then unused.)

## Build and test
    overlay/build.sh; hmi/build.sh; car/build.sh       # hmi/build.sh also runs the button tests
    car/test/test.sh                                   # install, uninstall, supervisor on a mock unit

## In the car: what to look at
- `/tmp/babycam.log`: overlay. `/tmp/carplay_wrapper.log`: monitor.
- Good start: "displayable 96 adopted", "decoder started", "first camera picture drawn".
- Button right of the knob: press = show/hide, hold = move and resize.
- Check separately with the tile on: cluster map in CarPlay still runs (third hardware decoder).
