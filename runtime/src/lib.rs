// The Rust side of the test build.
//
// It opens the pack on the SD card, hands it to the deko3d code, and runs the
// frame loop.

#![no_std]

extern "C" {
    fn nx_pack_open(path: *const u8, error: *mut i32) -> *mut u8;
    fn nx_pack_close(pack: *mut u8);
    fn nx_gfx_init(pack: *mut u8) -> i32;
    fn nx_gfx_frame();
    fn nx_should_quit() -> i32;
    fn nx_gfx_exit();
    fn nx_error_screen(code: i32);
    fn nx_log(msg: *const u8);
    fn nx_log_reset();
    fn nx_snd_open(path: *const u8) -> i32;
    fn nx_snd_exit();
}

const PACK_PATH: &[u8] = b"sdmc:/switch/fnia_nx/pack.bin\0";
const SND_PATH: &[u8] = b"sdmc:/switch/fnia_nx/snd.bin\0";

fn log(line: &'static [u8]) {
    unsafe { nx_log(line.as_ptr()) };
}

#[no_mangle]
pub extern "C" fn nx_main() -> i32 {
    unsafe { nx_log_reset() };
    log(b"start\0");

    // Sound is optional: a missing snd.bin leaves the game silent.
    unsafe { nx_snd_open(SND_PATH.as_ptr()) };

    let mut error: i32 = 0;
    let pack = unsafe { nx_pack_open(PACK_PATH.as_ptr(), &mut error) };
    if pack.is_null() {
        log(b"pack load failed\0");
        unsafe { nx_error_screen(error) };
        return error;
    }

    let rc = unsafe { nx_gfx_init(pack) };
    if rc != 0 {
        unsafe { nx_pack_close(pack) };
        log(b"gfx init failed\0");
        unsafe { nx_error_screen(rc) };
        return rc;
    }

    while unsafe { nx_should_quit() } == 0 {
        unsafe { nx_gfx_frame() };
    }
    log(b"quit pressed\0");
    unsafe { nx_snd_exit() };
    unsafe { nx_gfx_exit() };
    unsafe { nx_pack_close(pack) };
    0
}

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    unsafe { nx_snd_exit() };
    unsafe { nx_gfx_exit() };
    loop {}
}
