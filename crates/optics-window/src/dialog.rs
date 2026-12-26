use crate::sys;
use std::ffi::CString;

/// Open the host desktop's native file picker. Returns the selected file
/// URI (e.g. `"file:///home/user/foo.txt"`) or `None` if the user cancelled
/// or the portal is unavailable.
pub fn pick_file(title: Option<&str>) -> Option<String> {
    FileDialog {
        title,
        ..FileDialog::new()
    }
    .pick_path()
    .ok()
}

/// Open the host desktop's native folder picker. Returns the selected folder
/// URI or `None` if the user cancelled or the portal is unavailable.
pub fn pick_folder(title: Option<&str>) -> Option<String> {
    FileDialog {
        title,
        ..FileDialog::new()
    }
    .directory_only(true)
    .pick_path()
    .ok()
}

/// Convert a picker result (`file://` URI) into a local filesystem path.
/// Returns `None` when the URI is malformed, names a remote authority, or
/// decodes to a string containing a NUL or invalid UTF-8.
///
/// ```
/// # use optics_window::file_uri_to_path;
/// assert_eq!(file_uri_to_path("file:///home/my%20docs/a.png").as_deref(),
///            Some("/home/my docs/a.png"));
/// assert_eq!(file_uri_to_path("file://server/share/x"), None);
/// ```
pub fn file_uri_to_path(uri: &str) -> Option<String> {
    let c = CString::new(uri).ok()?;
    // Percent decoding can only shorten the input.
    let mut buf = vec![0u8; c.as_bytes_with_nul().len()];
    let opts = sys::optics_window_file_uri_to_path_opts {
        uri: c.as_ptr(),
        out_path: buf.as_mut_ptr().cast(),
        out_cap: buf.len(),
    };
    let rc = unsafe { sys::optics_window_file_uri_to_path(&opts) };
    if rc != 0 {
        return None;
    }
    let len = buf.iter().position(|b| *b == 0).unwrap_or(buf.len());
    buf.truncate(len);
    String::from_utf8(buf).ok()
}

/// Errors reported by the file dialog and its URI conversion.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PickError {
    /// The user dismissed the dialog.
    Cancelled,
    /// No dialog service on this platform/build (see [`crate::supports`]).
    Unavailable,
    /// The result exceeded the buffer limit.
    Truncated,
    /// The platform returned bytes that are not valid UTF-8. This is a
    /// backend defect, not user input — the raw bytes were lost.
    InvalidUtf8,
}

impl std::fmt::Display for PickError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            PickError::Cancelled => write!(f, "user cancelled the dialog"),
            PickError::Unavailable => write!(f, "no file-dialog service available"),
            PickError::Truncated => write!(f, "result exceeded the buffer"),
            PickError::InvalidUtf8 => write!(f, "dialog returned invalid UTF-8"),
        }
    }
}

impl std::error::Error for PickError {}

/// Ask the user where to save a file. `default_name` suggests a filename.
/// The file is NOT created; opening it for writing is the caller's job.
pub fn pick_save_path(
    title: Option<&str>,
    default_name: Option<&str>,
) -> Result<String, PickError> {
    FileDialog {
        title,
        ..FileDialog::new()
    }
    .pick_save_path(default_name)
}

/// Return all selected file URIs. Large selections may require a second
/// dialog with a larger buffer. See [`FileDialog::pick_paths`].
pub fn pick_files(title: Option<&str>) -> Result<Vec<String>, PickError> {
    FileDialog {
        title,
        ..FileDialog::new()
    }
    .pick_paths()
}

fn selection(buf: &[u8], used: usize, count: i32) -> Result<Vec<String>, PickError> {
    if count <= 0 || used >= buf.len() || buf[used] != 0 || !buf[..used].ends_with(&[0]) {
        return Err(PickError::Unavailable);
    }
    let uris = std::str::from_utf8(&buf[..used]).map_err(|_| PickError::InvalidUtf8)?;
    let paths: Vec<_> = uris.split_terminator('\0').map(str::to_owned).collect();
    if paths.len() != count as usize || paths.iter().any(String::is_empty) {
        return Err(PickError::Unavailable);
    }
    Ok(paths)
}

/// A name + glob pair limiting what the file dialogs offer.
///
/// `pattern` is a single glob (`"*.txt"`) or a semicolon-separated list
/// (`"*.txt;*.md"`). Mirrors `optics_window_file_filter` (all three backends
/// implement it: portal `a(sa(us))`, Win32 `COMDLG_FILTERSPEC`, Cocoa
/// `allowedFileTypes`).
#[derive(Debug, Clone, Copy)]
pub struct FileFilter<'a> {
    /// Human label shown by the platform dialog, e.g. `"Aseprite Sprite"`.
    pub name: Option<&'a str>,
    /// Glob expression(s), e.g. `"*.ase;*.aseprite"`.
    pub pattern: &'a str,
}

impl<'a> FileFilter<'a> {
    /// A filter with just a pattern (the pattern doubles as the label).
    pub const fn pattern(pattern: &'a str) -> Self {
        FileFilter {
            name: None,
            pattern,
        }
    }
}

/// Builder over `optics_window_file_dialog_opts`, exposing everything the C struct
/// carries that the convenience functions don't: filters, the starting
/// folder, and multi-select. Build one with [`FileDialog::new`], then call
/// [`FileDialog::pick_path`] / [`FileDialog::pick_paths`] /
/// [`FileDialog::pick_save_path`].
///
/// ```no_run
/// use optics_window::{FileDialog, FileFilter};
///
/// let chosen = FileDialog::new()
///     .title("Open Sprite")
///     .filter(FileFilter::pattern("*.ase;*.aseprite"))
///     .pick_path();
/// ```
#[derive(Debug, Clone)]
pub struct FileDialog<'a> {
    title: Option<&'a str>,
    initial_uri: Option<&'a str>,
    filters: Vec<FileFilter<'a>>,
    multiple: bool,
    directory_only: bool,
}

/// Everything the C call borrows: CStrings and the NULL-terminated filter
/// array must outlive the `optics_window_pick_*` call, so they are held here next
/// to the ready-to-pass `opts`. Dropping the holder drops them — after
/// the call has returned.
struct Prepared {
    _title: Option<CString>,
    _uri: Option<CString>,
    _names: Vec<CString>,
    _pats: Vec<CString>,
    _filters: Vec<sys::optics_window_file_filter>,
    opts: sys::optics_window_file_dialog_opts,
}

impl<'a> FileDialog<'a> {
    /// Start building a file dialog with default options; finish with
    /// [`FileDialog::pick_path`](Self::pick_path). Runs the platform portal
    /// (Wayland), IFileDialog (Win32), or NSSavePanel (Cocoa).
    pub fn new() -> Self {
        FileDialog {
            title: None,
            initial_uri: None,
            filters: Vec::new(),
            multiple: false,
            directory_only: false,
        }
    }

    /// Dialog title (UTF-8, optional).
    pub fn title(mut self, title: &'a str) -> Self {
        self.title = Some(title);
        self
    }

    /// `file://` URI the dialog opens at (optional).
    pub fn initial_uri(mut self, uri: &'a str) -> Self {
        self.initial_uri = Some(uri);
        self
    }

    /// Append a filter. Order is preserved; the first entry is what the
    /// dialog selects by default on most platforms.
    pub fn filter(mut self, filter: FileFilter<'a>) -> Self {
        self.filters.push(filter);
        self
    }

    /// Allow more than one selection (open modes only).
    pub fn multiple(mut self, enable: bool) -> Self {
        self.multiple = enable;
        self
    }

    /// Restrict the picker to directories (implies the folder dialog).
    pub fn directory_only(mut self, enable: bool) -> Self {
        self.directory_only = enable;
        self
    }

    fn prepare(&self) -> Prepared {
        let title = self.title.and_then(|t| CString::new(t).ok());
        let uri = self.initial_uri.and_then(|t| CString::new(t).ok());
        let mut names = Vec::with_capacity(self.filters.len());
        let mut pats = Vec::with_capacity(self.filters.len());
        let mut filters = Vec::with_capacity(self.filters.len() + 1);
        for f in &self.filters {
            // Skip filters whose strings cannot be CStrings (interior NUL);
            // a partially-applied filter list is better than failing the
            // whole dialog.
            let Ok(p) = CString::new(f.pattern) else {
                continue;
            };
            // Every backend treats a null name as the end of the array.
            let label = f.name.filter(|name| !name.is_empty()).unwrap_or(f.pattern);
            let Ok(n) = CString::new(label) else {
                continue;
            };
            filters.push(sys::optics_window_file_filter {
                name: n.as_ptr(),
                pattern: p.as_ptr(),
            });
            names.push(n);
            pats.push(p);
        }
        // NULL-terminated array (name == NULL terminates per the C contract).
        filters.push(sys::optics_window_file_filter {
            name: std::ptr::null(),
            pattern: std::ptr::null(),
        });
        let opts = sys::optics_window_file_dialog_opts {
            title: title
                .as_ref()
                .map(|c| c.as_ptr())
                .unwrap_or(std::ptr::null()),
            initial_uri: uri.as_ref().map(|c| c.as_ptr()).unwrap_or(std::ptr::null()),
            filters: if names.is_empty() {
                std::ptr::null()
            } else {
                filters.as_ptr()
            },
            multiple_selection: self.multiple,
            directory_only: self.directory_only,
            ..Default::default()
        };
        Prepared {
            _title: title,
            _uri: uri,
            _names: names,
            _pats: pats,
            _filters: filters,
            opts,
        }
    }

    fn map_single_rc(buf: &mut Vec<u8>, rc: i32) -> Result<String, PickError> {
        match rc {
            0 => {
                let len = buf.iter().position(|b| *b == 0).unwrap_or(buf.len());
                buf.truncate(len);
                String::from_utf8(std::mem::take(buf)).map_err(|_| PickError::InvalidUtf8)
            }
            code if code == sys::OPTICS_WINDOW_PICK_CANCELLED => Err(PickError::Cancelled),
            code if code == sys::OPTICS_WINDOW_PICK_UNAVAILABLE => Err(PickError::Unavailable),
            code if code == sys::OPTICS_WINDOW_PICK_TRUNCATED => Err(PickError::Truncated),
            _ => Err(PickError::Unavailable),
        }
    }

    /// Single-selection open. Returns the chosen `file://` URI; convert
    /// with [`file_uri_to_path`] for a filesystem path.
    pub fn pick_path(&self) -> Result<String, PickError> {
        let p = self.prepare();
        let mut buf = vec![0u8; 8192];
        let opts = sys::optics_window_file_dialog_opts {
            out_path: buf.as_mut_ptr().cast(),
            out_cap: buf.len(),
            ..p.opts
        };
        let rc = unsafe {
            if self.directory_only {
                sys::optics_window_pick_folder(&opts)
            } else {
                sys::optics_window_pick_file(&opts)
            }
        };
        Self::map_single_rc(&mut buf, rc)
    }

    /// Return every chosen `file://` URI. If the selection exceeds 64 KiB,
    /// reopen the dialog with a larger buffer, up to 16 MiB.
    pub fn pick_paths(&self) -> Result<Vec<String>, PickError> {
        let p = self.prepare();
        let mut cap = 64 * 1024usize;
        loop {
            let mut buf = vec![0u8; cap];
            let mut used = 0usize;
            let opts = sys::optics_window_file_dialog_opts {
                out_path: buf.as_mut_ptr().cast(),
                out_cap: buf.len(),
                out_bytes_used: &mut used,
                ..p.opts
            };
            let rc = unsafe { sys::optics_window_pick_files(&opts) };
            match rc {
                sys::OPTICS_WINDOW_PICK_TRUNCATED => {
                    cap = used.saturating_add(1).max(cap * 2);
                    if cap > 16 * 1024 * 1024 {
                        return Err(PickError::Truncated);
                    }
                }
                sys::OPTICS_WINDOW_PICK_CANCELLED => return Err(PickError::Cancelled),
                _ => return selection(&buf, used, rc),
            }
        }
    }

    /// Save dialog with filters and a suggested default name. The file is
    /// NOT created; opening it for writing is the caller's job.
    pub fn pick_save_path(&self, default_name: Option<&str>) -> Result<String, PickError> {
        let p = self.prepare();
        let name_c = default_name.and_then(|t| CString::new(t).ok());
        let mut buf = vec![0u8; 8192];
        let opts = sys::optics_window_file_dialog_opts {
            default_name: name_c
                .as_ref()
                .map(|c| c.as_ptr())
                .unwrap_or(std::ptr::null()),
            out_path: buf.as_mut_ptr().cast(),
            out_cap: buf.len(),
            ..p.opts
        };
        let rc = unsafe { sys::optics_window_pick_save_path(&opts) };
        Self::map_single_rc(&mut buf, rc)
    }
}

impl Default for FileDialog<'_> {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn local_uri_decoding_is_bounded_by_the_input() {
        let path = format!("/{}", "a".repeat(8192));
        assert_eq!(file_uri_to_path(&format!("file://{path}")), Some(path));
        assert_eq!(file_uri_to_path("file:///a%00b"), None);
        assert_eq!(file_uri_to_path("file:///%ff"), None);
    }

    #[test]
    fn multi_selection_requires_complete_utf8_uris() {
        assert_eq!(selection(b"a\0b\0\0", 4, 2).unwrap(), ["a", "b"]);
        assert_eq!(selection(b"a\0b\0", 4, 2), Err(PickError::Unavailable));
        assert_eq!(selection(b"a\0\0", 2, 2), Err(PickError::Unavailable));
        assert_eq!(selection(b"a\0\xff\0\0", 4, 2), Err(PickError::InvalidUtf8));
    }

    #[test]
    fn pattern_only_filter_does_not_terminate_the_array() {
        let prepared = FileDialog::new()
            .filter(FileFilter::pattern("*.png"))
            .prepare();
        assert!(!prepared._filters[0].name.is_null());
        assert_eq!(prepared._names[0].as_bytes(), b"*.png");
        assert!(prepared._filters[1].name.is_null());
    }

    #[test]
    fn file_dialog_builders_set_fields() {
        let filter = FileFilter {
            name: Some("Text files"),
            pattern: "*.txt",
        };
        let dlg = FileDialog::new()
            .title("Save report")
            .initial_uri("file:///tmp")
            .filter(filter)
            .multiple(true)
            .directory_only(true);
        assert_eq!(dlg.title, Some("Save report"));
        assert_eq!(dlg.initial_uri, Some("file:///tmp"));
        assert_eq!(dlg.filters.len(), 1);
        assert_eq!(dlg.filters[0].name, Some("Text files"));
        assert_eq!(dlg.filters[0].pattern, "*.txt");
        assert!(dlg.multiple);
        assert!(dlg.directory_only);
    }
}
