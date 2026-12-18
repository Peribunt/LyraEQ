//! Default output endpoint sample rate detection and rate prioritization.

/// Returns the default render endpoint's WASAPI mix-format sample rate.
///
/// Returns `None` on non-Windows or when the endpoint cannot be queried or
/// reports a zero rate.
#[cfg(target_os = "windows")]
pub fn default_output_sample_rate() -> Option<u32> {
    use std::ffi::c_void;
    use windows::Win32::Foundation::RPC_E_CHANGED_MODE;
    use windows::Win32::Media::Audio::{
        IAudioClient, IMMDeviceEnumerator, MMDeviceEnumerator, EDataFlow, ERole,
    };
    use windows::Win32::System::Com::{
        CoCreateInstance, CoInitializeEx, CoTaskMemFree, CoUninitialize, CLSCTX_ALL,
        COINIT_MULTITHREADED,
    };

    let hr = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    let uninit = if hr.is_ok() {
        true
    } else if hr.0 == RPC_E_CHANGED_MODE.0 {
        false
    } else {
        return None;
    };

    let rate = (|| {
        let enumerator: IMMDeviceEnumerator =
            unsafe { CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL) }.ok()?;
        let device = unsafe { enumerator.GetDefaultAudioEndpoint(EDataFlow(0), ERole(0)) }.ok()?;
        let client: IAudioClient = unsafe { device.Activate(CLSCTX_ALL, None) }.ok()?;
        let raw = unsafe { client.GetMixFormat() }.ok()?;
        if raw.is_null() {
            return None;
        }
        let rate = unsafe { (*raw).nSamplesPerSec };
        unsafe {
            CoTaskMemFree(Some(raw as *const c_void));
        }
        if rate == 0 {
            None
        } else {
            Some(rate)
        }
    })();

    if uninit {
        unsafe {
            CoUninitialize();
        }
    }
    rate
}

/// Returns `None` on non-Windows systems.
#[cfg(not(target_os = "windows"))]
pub fn default_output_sample_rate() -> Option<u32> {
    None
}

/// Orders supported sample rates so the active endpoint rate is tried first,
/// falling back to 48 kHz when supported, and otherwise preserving the input
/// order. Never introduces duplicates or drops entries.
pub fn prioritized_rates(active: Option<u32>, supported: &[u32]) -> Vec<u32> {
    let mut rates = supported.to_vec();
    let preferred = match active {
        Some(rate) if rates.contains(&rate) => Some(rate),
        _ if rates.contains(&48_000) => Some(48_000),
        _ => None,
    };
    if let Some(rate) = preferred {
        if let Some(index) = rates.iter().position(|&candidate| candidate == rate) {
            let selected = rates.remove(index);
            rates.insert(0, selected);
        }
    }
    rates
}

#[cfg(test)]
mod tests {
    use super::prioritized_rates;

    #[test]
    fn active_supported_moves_to_front() {
        assert_eq!(
            prioritized_rates(Some(44_100), &[48_000, 44_100, 96_000]),
            vec![44_100, 48_000, 96_000]
        );
    }

    #[test]
    fn active_unsupported_falls_back_to_48000() {
        assert_eq!(
            prioritized_rates(Some(44_100), &[96_000, 48_000, 32_000]),
            vec![48_000, 96_000, 32_000]
        );
    }

    #[test]
    fn no_active_prefers_48000() {
        assert_eq!(
            prioritized_rates(None, &[96_000, 48_000, 44_100]),
            vec![48_000, 96_000, 44_100]
        );
    }

    #[test]
    fn no_active_without_48000_preserves_order() {
        assert_eq!(
            prioritized_rates(None, &[96_000, 44_100, 32_000]),
            vec![96_000, 44_100, 32_000]
        );
    }

    #[test]
    fn active_unsupported_without_48000_preserves_order() {
        assert_eq!(
            prioritized_rates(Some(192_000), &[44_100, 96_000]),
            vec![44_100, 96_000]
        );
    }

    #[test]
    fn rate_already_first_preserves_order() {
        assert_eq!(
            prioritized_rates(Some(48_000), &[48_000, 44_100, 96_000]),
            vec![48_000, 44_100, 96_000]
        );
    }
}
