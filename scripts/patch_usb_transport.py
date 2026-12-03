"""Generate guarded, build-local TinyUSB overlays; never edit the SDK."""
from pathlib import Path
import argparse


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Unexpected TinyUSB source layout: ' + old[:90])
    return text.replace(old, new, 1)


def driver(text):
    text = replace_once(text, 'static bool _sof_enable = false;',
        'static bool _sof_enable = false;\n'
        '// SET_ADDRESS must take effect at the status ACK, independently of tud_task.\n'
        'static volatile uint16_t core_pending_address; // bit 8 means valid (address zero is valid)\n'
        '#if SEEK_DIAGNOSTICS\nstatic uint32_t core_usb_irq_started_us;\n'
        'volatile uint32_t core_usb_address_irq_max_us, core_usb_address_count;\n#endif')
    text = replace_once(text, '      if (done) {\n        // Notify',
        '      if (done) {\n'
        '        if (ep->ep_addr == 0x80 && (core_pending_address & 0x100)) {\n'
        '#if SEEK_DIAGNOSTICS\n'
        '          uint32_t elapsed=time_us_32()-core_usb_irq_started_us;\n'
        '          if(elapsed>core_usb_address_irq_max_us)core_usb_address_irq_max_us=elapsed;\n'
        '          ++core_usb_address_count;\n#endif\n'
        '          usb_hw->dev_addr_ctrl = core_pending_address & 0x7f;\n'
        '          core_pending_address = 0;\n'
        '        }\n        // Notify')
    text = replace_once(text, 'static void __tusb_irq_path_func(dcd_rp2040_irq)(void) {',
        'static void __tusb_irq_path_func(dcd_rp2040_irq)(void) {\n'
        '#if SEEK_DIAGNOSTICS\n  core_usb_irq_started_us=time_us_32();\n#endif')
    for old in ('TU_ATTR_ALWAYS_INLINE static inline void reset_ep0(void) {',
                'bool dcd_init(uint8_t rhport, const tusb_rhport_init_t* rh_init) {',
                'bool dcd_deinit(uint8_t rhport) {',
                'void dcd_disconnect(__unused uint8_t rhport) {'):
        text = replace_once(text, old, old + '\n  core_pending_address = 0;')
    text = replace_once(text, '    usb_hw->dev_addr_ctrl = 0;',
                        '    core_pending_address = 0;\n    usb_hw->dev_addr_ctrl = 0;')
    text = replace_once(text, '  hw_endpoint_xfer(0x80, NULL, 0);',
        '  uint32_t core_irq_save = save_and_disable_interrupts();\n'
        '  core_pending_address = 0x100 | (dev_addr & 0x7f);\n'
        '  hw_endpoint_xfer(0x80, NULL, 0);\n'
        '  restore_interrupts(core_irq_save);')
    text = replace_once(text, '    usb_hw->dev_addr_ctrl = (uint8_t) request->wValue;',
                        '    // Already applied in the status-completion IRQ. Never replay a stale address.')
    text = replace_once(text,
        '    // A stall on EP0 has to be armed so it can be cleared on the next setup packet',
        '    core_pending_address = 0;\n'
        '    // A stall on EP0 has to be armed so it can be cleared on the next setup packet')
    return text


def device_task(text):
    return replace_once(text, '  // Loop until there is no more events in the queue\n  while (1) {',
        '  // Bound background IRQ work for Zeptocore; other targets retain upstream behavior.\n'
        '#if CORE_MIDI_TRANSPORT\n  unsigned core_events_left = 16;\n'
        '  while (core_events_left--) {\n#else\n  while (1) {\n#endif')


def generate(source, output):
    files = {
        'dcd_rp2040.c': (source / 'portable/raspberrypi/rp2040/dcd_rp2040.c', driver),
        'usbd.c': (source / 'device/usbd.c', device_task),
    }
    # Validate all layouts before writing either output.
    contents = {name: transform(path.read_text()) for name, (path, transform) in files.items()}
    output.mkdir(parents=True, exist_ok=True)
    for name, text in contents.items():
        path = output / name
        if not path.exists() or path.read_text() != text:
            path.write_text(text)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    generate(args.source, args.output)
