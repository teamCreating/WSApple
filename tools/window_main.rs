#![cfg_attr(windows, windows_subsystem = "windows")]

mod window;

use clap::Parser;

fn main() {
    let result = window::Window::try_parse()
        .map_err(anyhow::Error::from)
        .and_then(|options| options.execute(false, true));
    let (code, message) = match result {
        Ok(0) => return,
        Ok(code) => (code, format!("The application exited with code {code}.")),
        Err(error) => (1, format!("{error:#}")),
    };
    #[cfg(windows)]
    {
        use windows_sys::Win32::UI::WindowsAndMessaging::{MB_ICONERROR, MessageBoxW};
        let text: Vec<_> = message.encode_utf16().chain([0]).collect();
        let title: Vec<_> = "WSApple".encode_utf16().chain([0]).collect();
        // Both strings are nul-terminated and live until the dialog closes.
        unsafe {
            MessageBoxW(
                std::ptr::null_mut(),
                text.as_ptr(),
                title.as_ptr(),
                MB_ICONERROR,
            )
        };
    }
    #[cfg(not(windows))]
    eprintln!("{message}");
    std::process::exit(code);
}
