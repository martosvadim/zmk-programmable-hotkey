# ZMK Programmable Hotkey

Runtime-programmable hotkey slots for ZMK.

Each slot stores one hotkey: any combination of `Ctrl`, `Shift`, `Alt`, and
`Gui` modifiers plus one main HID key. It is intended for macro keys such as
`M1`-`M6`, not for arbitrary key sequences.

## Behaviors

- `&phk N` plays slot `N`.
- `&phk_rec N` starts or stops recording slot `N`.

Example keymap setup:

```dts
/ {
    behaviors {
        phk: programmable_hotkey {
            compatible = "zmk,behavior-programmable-hotkey";
            #binding-cells = <1>;
            defaults = <LS(F10) LS(F9) LC(F2) F8 F7 F9>;
        };

        phk_rec: programmable_hotkey_record {
            compatible = "zmk,behavior-programmable-hotkey-record";
            #binding-cells = <1>;
        };
    };
};
```

Recorded slots are saved through Zephyr settings.
