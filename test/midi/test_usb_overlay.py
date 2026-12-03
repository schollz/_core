"""Run the generated driver completion code against a fake USB controller."""
from pathlib import Path
import importlib.util
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('overlay', ROOT/'scripts/patch_usb_transport.py')
overlay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(overlay)
SOURCE = ROOT/'pico-sdk/lib/tinyusb/src'


def function(text, marker):
    start = text.index(marker)
    begin = text.index('{', start)
    depth = 1
    end = begin+1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


class OverlayTests(unittest.TestCase):
    def test_layout_failure_is_closed(self):
        with self.assertRaises(ValueError):
            overlay.driver('unknown upstream driver')
        with self.assertRaises(ValueError):
            overlay.device_task('unknown upstream task')

    @unittest.skipUnless(SOURCE.exists(), 'initialize pinned Pico SDK to test actual driver')
    def test_build_local_repeatable_and_status_timing(self):
        original = (SOURCE/'portable/raspberrypi/rp2040/dcd_rp2040.c').read_bytes()
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            overlay.generate(SOURCE, directory)
            generated = directory/'dcd_rp2040.c'
            stamp = generated.stat().st_mtime_ns
            overlay.generate(SOURCE, directory)
            self.assertEqual(generated.stat().st_mtime_ns, stamp)
            self.assertEqual((SOURCE/'portable/raspberrypi/rp2040/dcd_rp2040.c').read_bytes(), original)
            driver = generated.read_text()
            functions = '\n'.join(function(driver, marker) for marker in (
                'static void __tusb_irq_path_func(hw_handle_buff_status)',
                'TU_ATTR_ALWAYS_INLINE static inline void reset_ep0',
                'void dcd_set_address', 'void dcd_edpt0_status_complete'))
            harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef unsigned uint;
#ifndef __unused
#define __unused
#endif
//
#define __tusb_irq_path_func(x) x
#define TU_ATTR_ALWAYS_INLINE
#define USB_MAX_ENDPOINTS 2
#define TUSB_DIR_IN 1
#define TUSB_DIR_OUT 0
#define USB_EP_ABORT_EP0_IN_BITS 1
#define USB_EP_ABORT_EP0_OUT_BITS 2
#define USB_BUF_CTRL_DATA1_PID 0
#define USB_BUF_CTRL_SEL 0
#define XFER_RESULT_SUCCESS 0
#define TUSB_REQ_RCPT_DEVICE 0
#define TUSB_REQ_TYPE_STANDARD 0
#define TUSB_REQ_SET_ADDRESS 5
#define pico_trace(...) ((void)0)
struct controller { uint32_t buf_status,dev_addr_ctrl,abort,abort_done; } hw,clr,set;
static struct controller *usb_hw=&hw,*usb_hw_clear=&clr,*usb_hw_set=&set;
struct hw_endpoint { uint8_t ep_addr; bool active,done; unsigned xferred_len,next_pid; } eps[2][2];
typedef struct { struct { unsigned recipient,type; } bmRequestType_bit; unsigned bRequest,wValue; } tusb_control_request_t;
static volatile uint16_t core_pending_address;
static unsigned events,expected_address;
static uint32_t save_and_disable_interrupts(void) { return 0; }
static void restore_interrupts(uint32_t state) { (void)state; }
static struct hw_endpoint *hw_endpoint_get_by_num(unsigned num,unsigned dir) {return &eps[num][dir];}
static bool hw_endpoint_xfer_continue(struct hw_endpoint *ep) {return ep->done;}
static void hw_endpoint_reset_transfer(struct hw_endpoint *ep) {ep->active=false;}
static void dcd_event_xfer_complete(unsigned a,unsigned ep,unsigned n,unsigned result,bool irq) {
 (void)a;(void)ep;(void)n;(void)result;assert(irq);++events;
 assert(hw.dev_addr_ctrl==expected_address); // Address applied before deferred notification.
}
static void hw_endpoint_xfer(unsigned ep,void *buffer,unsigned length) {
 assert(ep==0x80 && !buffer && !length); // status armed, address still unchanged
 eps[0][1].active=true;
}
static unsigned rp2040_chip_version(void) {return 1;}
static void _hw_endpoint_buffer_control_set_value32(struct hw_endpoint *ep,unsigned value) {(void)ep;(void)value;}
'''
            harness += functions
            harness += r'''
static void complete(unsigned endpoint,unsigned direction,bool done) {
 eps[endpoint][direction].ep_addr=endpoint|(direction?0x80:0);
 eps[endpoint][direction].done=done;
 hw.buf_status=1u<<(endpoint*2+(direction?0:1));
 hw_handle_buff_status();
}
int main(void) {
 hw.dev_addr_ctrl=3;expected_address=3;
 dcd_set_address(0,7);assert(hw.dev_addr_ctrl==3);
 complete(1,1,true);assert(hw.dev_addr_ctrl==3); // unrelated endpoint
 complete(0,1,false);assert(hw.dev_addr_ctrl==3); // incomplete status
 expected_address=7;complete(0,1,true);assert(hw.dev_addr_ctrl==7 && !core_pending_address);
 // A bus reset/new request must not be overwritten by the delayed old callback.
 tusb_control_request_t old={.bRequest=5,.wValue=7};
 hw.dev_addr_ctrl=0;dcd_edpt0_status_complete(0,&old);assert(hw.dev_addr_ctrl==0);
 dcd_set_address(0,0);expected_address=0;complete(0,1,true);assert(!core_pending_address);
 dcd_set_address(0,9);reset_ep0();assert(!core_pending_address);
 complete(0,1,true);assert(hw.dev_addr_ctrl==0);
 assert(events==4);
}
'''
            test = directory/'test.c'
            test.write_text(harness)
            binary = directory/'test'
            subprocess.run([os.environ.get('CC','cc'), '-std=c11','-Wall','-Wextra','-Werror',
                            '-Wno-unused-parameter','-fsanitize=address,undefined', str(test),'-o',str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main()
