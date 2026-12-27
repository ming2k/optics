use std::ffi::CString;

/// Length of the inline buffer [`NulTerminated`] hands to C.
///
/// Widget ids and the labels that ride on them are short; 128 bytes covers
/// every id in practice and the overwhelming majority of labels. Longer text
/// (a track title, a paragraph) falls back to the heap.
pub(crate) const CSTR_INLINE: usize = 128;

/// A NUL-terminated view of a `&str` for the C surface.
///
/// `CString::new` allocates, and every widget call passes at least one id — a
/// page with forty widgets paid ~120 mallocs per frame from this binding alone.
/// That defeats the zero-allocation steady-state frame the C side guarantees
/// (ADR-0109): `libs/ui/tests/test_zero_alloc.c` interposes the C allocator and
/// cannot see allocations the Rust wrapper makes on its way in, so the
/// invariant held in C and leaked out here.
///
/// The buffer is inline for short strings and heap-backed otherwise. Usage is
/// unchanged (`c.as_ptr()`), and the pointer is valid for as long as the value
/// lives — which is the enclosing call, exactly like the `CString` it replaces.
pub(crate) struct NulTerminated<const N: usize> {
    inline: [u8; N],
    heap: Option<CString>,
}

impl<const N: usize> NulTerminated<N> {
    pub(crate) fn new(value: &str) -> Self {
        // An interior NUL would silently truncate the C string; that is a
        // programming error in the caller's id or label, not a runtime
        // condition, so it is loud.
        assert!(
            !value.as_bytes().contains(&0),
            "string passed to a widget contains an interior NUL"
        );
        if value.len() < N {
            let mut inline = [0_u8; N];
            inline[..value.len()].copy_from_slice(value.as_bytes());
            Self { inline, heap: None }
        } else {
            Self {
                inline: [0_u8; N],
                heap: Some(CString::new(value).expect("interior NUL checked above")),
            }
        }
    }

    pub(crate) fn as_ptr(&self) -> *const std::ffi::c_char {
        match &self.heap {
            Some(heap) => heap.as_ptr(),
            None => self.inline.as_ptr().cast(),
        }
    }
}

/// Build a NUL-terminated view, panicking on an interior NUL (a programming
/// error in the caller's literal, not a runtime condition).
pub(crate) fn cstr(s: &str) -> NulTerminated<CSTR_INLINE> {
    NulTerminated::new(s)
}
