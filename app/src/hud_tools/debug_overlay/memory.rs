//! Resident memory of this client process for the overlay, where the OS publishes it.

use std::fmt::{self, Write};

/// Current and peak resident bytes; platforms without a report show nothing.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(super) struct Resident {
    current: Option<u64>,
    peak: Option<u64>,
}

impl Resident {
    /// Reads the process counters, once per reporting interval rather than per frame.
    pub(super) fn read() -> Self {
        #[cfg(any(target_os = "linux", target_os = "android"))]
        {
            let status = std::fs::read_to_string("/proc/self/status").unwrap_or_default();
            Self {
                current: status_bytes(&status, "VmRSS:"),
                peak: status_bytes(&status, "VmHWM:"),
            }
        }
        #[cfg(not(any(target_os = "linux", target_os = "android")))]
        {
            Self::default()
        }
    }

    /// Whether any counter is available to show.
    pub(super) const fn is_available(&self) -> bool {
        self.current.is_some() || self.peak.is_some()
    }

    /// Formats resident and peak sizes in MiB.
    pub(super) fn write_row(&self, row: &mut String) -> fmt::Result {
        row.push_str("Memory: ");
        match (self.current, self.peak) {
            (Some(current), Some(peak)) => write!(
                row,
                "{:.0} MiB resident, {:.0} MiB peak",
                mib(current),
                mib(peak)
            )?,
            (Some(current), None) => write!(row, "{:.0} MiB resident", mib(current))?,
            (None, Some(peak)) => write!(row, "{:.0} MiB peak", mib(peak))?,
            (None, None) => row.push_str("unavailable"),
        }
        Ok(())
    }
}

/// Converts a `/proc/self/status` kilobyte field to bytes.
#[cfg(any(target_os = "linux", target_os = "android"))]
fn status_bytes(status: &str, field: &str) -> Option<u64> {
    let value = status.lines().find_map(|line| line.strip_prefix(field))?;
    let kib: u64 = value.split_whitespace().next()?.parse().ok()?;
    kib.checked_mul(1024)
}

/// Bytes to the MiB the row displays.
fn mib(bytes: u64) -> f64 {
    bytes as f64 / (1024.0 * 1024.0)
}

#[cfg(all(test, any(target_os = "linux", target_os = "android")))]
mod tests {
    use super::*;

    /// Missing, malformed and unrelated fields report nothing instead of a zero size.
    #[test]
    fn status_fields_parse_only_with_a_kilobyte_value() {
        let status = "Name:\tclient\nVmRSS:\t  524288 kB\nVmHWM:\t1048576 kB\nVmSwap:\n";
        assert_eq!(status_bytes(status, "VmRSS:"), Some(512 * 1024 * 1024));
        assert_eq!(status_bytes(status, "VmHWM:"), Some(1024 * 1024 * 1024));
        assert_eq!(status_bytes(status, "VmSwap:"), None);
        assert_eq!(status_bytes(status, "VmData:"), None);
    }

    /// Only resident counters that the kernel published appear in the row.
    #[test]
    fn rows_report_available_memory_or_nothing() {
        let mut row = String::new();
        Resident::default().write_row(&mut row).unwrap();
        assert_eq!(row, "Memory: unavailable");
        assert!(!Resident::default().is_available());

        let resident = Resident {
            current: Some(768 * 1024 * 1024),
            peak: Some(1024 * 1024 * 1024),
        };
        row.clear();
        resident.write_row(&mut row).unwrap();
        assert_eq!(row, "Memory: 768 MiB resident, 1024 MiB peak");
        assert!(resident.is_available());

        row.clear();
        Resident {
            current: Some(512 * 1024 * 1024),
            peak: None,
        }
        .write_row(&mut row)
        .unwrap();
        assert_eq!(row, "Memory: 512 MiB resident");
    }
}
