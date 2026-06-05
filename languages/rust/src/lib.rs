//! # fss — Rust language binding for the Federated Simulation Standard
//!
//! This is a **language binding** (per `languages/README.md`): the
//! carrier-agnostic glue that lets a model written in Rust be an FSS node. It
//! mirrors the reference C ABI (`abi/include/fss/*.h`) as `#[repr(C)]` types and
//! provides the scaffolding to author an **artefact** — a `cdylib` the
//! binary-loader transports (`transports/inproc`, …) `dlopen` and drive.
//!
//! It is deliberately NOT a self-contained loopback demo (those were removed):
//! an artefact built with this binding is loaded by a real transport and
//! federated against models in other languages. See `examples/` for consumers.
//!
//! ## Authoring an artefact
//!
//! ```ignore
//! use fss::{Artefact, Carrier, Endpoint, Node, FSS_SEND_OK};
//!
//! struct MyTarget { node: Node }
//!
//! impl Artefact for MyTarget {
//!     fn create(_name: &str) -> Self {
//!         let mut node = Node::new();
//!         node.add_endpoint("in", |c: &mut Carrier| {
//!             // mutate c.data() in place, return a status
//!             FSS_SEND_OK
//!         });
//!         MyTarget { node }
//!     }
//!     fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
//!         self.node.endpoint_ptr(name)
//!     }
//! }
//!
//! fss::fss_export_artefact!(MyTarget);   // emits fss_create / fss_get_endpoint / fss_destroy
//! ```

use std::collections::HashMap;
use std::ffi::c_void;
use std::os::raw::c_int;

/// Transport status codes (mirror `enum` in `abi/include/fss/transport_abi.h`).
pub const FSS_SEND_OK: c_int = 0;
pub const FSS_SEND_UNBOUND: c_int = 1;
pub const FSS_SEND_NO_RECEIVER: c_int = 2;

/// Mirror of `fss_carrier_t` (`abi/include/fss/carrier.h`). `data_ptr`/`meta_ptr`
/// are process pointers in memory (offsets on the wire). Strict 40-byte layout.
#[repr(C)]
pub struct Carrier {
    pub id: u64,
    pub data_ptr: *mut c_void,
    pub data_size: u64,
    pub meta_ptr: *mut c_void,
    pub meta_size: u64,
}

impl Carrier {
    /// The data region as a byte slice (empty if null/zero-length).
    ///
    /// # Safety
    /// The carrier must be valid for the duration of the call (the FSS carrier
    /// lifetime contract: valid only inside `receive`).
    pub unsafe fn data(&self) -> &[u8] {
        if self.data_ptr.is_null() || self.data_size == 0 {
            &[]
        } else {
            std::slice::from_raw_parts(self.data_ptr as *const u8, self.data_size as usize)
        }
    }

    /// Mutable view of the data region (for in-place response / mutation).
    ///
    /// # Safety
    /// As [`Carrier::data`]; the caller must not retain the slice past `receive`.
    pub unsafe fn data_mut(&mut self) -> &mut [u8] {
        if self.data_ptr.is_null() || self.data_size == 0 {
            &mut []
        } else {
            std::slice::from_raw_parts_mut(self.data_ptr as *mut u8, self.data_size as usize)
        }
    }
}

/// Delivery callback — both inbound (`receive`) and outbound (`send`).
/// `Option<extern "C" fn ...>` is FFI-identical to the C function pointer
/// (`NULL` = `None`), matching `fss_carrier_fn`.
pub type CarrierFn = unsafe extern "C" fn(self_: *mut c_void, carrier: *mut Carrier) -> c_int;

/// Mirror of `fss_endpoint_t` (`abi/include/fss/endpoint.h`). 32-byte layout.
/// `send`/`send_ctx` are installed by the transport at bind; the binding only
/// ever fills `self_`/`receive`.
#[repr(C)]
pub struct Endpoint {
    pub self_: *mut c_void,
    pub receive: Option<CarrierFn>,
    pub send: Option<CarrierFn>,
    pub send_ctx: *mut c_void,
}

/// A Rust receive handler: invoked with the inbound carrier, returns a status.
type Handler = Box<dyn FnMut(&mut Carrier) -> c_int>;

/// One endpoint plus its Rust handler, heap-pinned (stable address) so the C
/// `Endpoint.self_` pointer we hand the transport stays valid.
struct EndpointEntry {
    ep: Endpoint,
    handler: Handler,
}

/// Static trampoline installed as `Endpoint.receive`: recovers the entry from
/// `self_` and dispatches to the Rust handler.
unsafe extern "C" fn receive_trampoline(self_: *mut c_void, carrier: *mut Carrier) -> c_int {
    if self_.is_null() || carrier.is_null() {
        return FSS_SEND_NO_RECEIVER;
    }
    let entry = &mut *(self_ as *mut EndpointEntry);
    (entry.handler)(&mut *carrier)
}

/// An FSS node: a set of named endpoints, each with a Rust receive handler.
/// An artefact owns a `Node` and resolves endpoints from it by name.
#[derive(Default)]
pub struct Node {
    endpoints: HashMap<String, Box<EndpointEntry>>,
}

impl Node {
    pub fn new() -> Self {
        Node { endpoints: HashMap::new() }
    }

    /// Register an inbound endpoint named `name` whose `receive` runs `handler`.
    pub fn add_endpoint<F>(&mut self, name: &str, handler: F)
    where
        F: FnMut(&mut Carrier) -> c_int + 'static,
    {
        let mut entry = Box::new(EndpointEntry {
            ep: Endpoint {
                self_: std::ptr::null_mut(),
                receive: Some(receive_trampoline),
                send: None,
                send_ctx: std::ptr::null_mut(),
            },
            handler: Box::new(handler),
        });
        // self_ points at the heap-pinned entry (stable across the Box move into
        // the map: only the Box pointer moves, not the EndpointEntry).
        entry.ep.self_ = (&mut *entry as *mut EndpointEntry) as *mut c_void;
        self.endpoints.insert(name.to_string(), entry);
    }

    /// Resolve a named endpoint to a stable `*mut Endpoint` (or null).
    /// The transport installs `send`/`send_ctx` on the returned struct at bind.
    pub fn endpoint_ptr(&mut self, name: &str) -> *mut Endpoint {
        match self.endpoints.get_mut(name) {
            Some(e) => &mut e.ep as *mut Endpoint,
            None => std::ptr::null_mut(),
        }
    }
}

/// Implemented by an artefact type; `fss_export_artefact!` wires it to the C ABI.
pub trait Artefact {
    /// Construct the artefact (the transport passes its instance name).
    fn create(name: &str) -> Self
    where
        Self: Sized;
    /// Resolve a named endpoint (typically `self.node.endpoint_ptr(name)`).
    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint;
}

/// Emit the C artefact ABI (`fss_create` / `fss_get_endpoint` / `fss_destroy`)
/// for a type implementing [`Artefact`]. Place once in an artefact `cdylib`.
#[macro_export]
macro_rules! fss_export_artefact {
    ($t:ty) => {
        /// # Safety: called by the transport with a valid name (or null).
        #[no_mangle]
        pub unsafe extern "C" fn fss_create(
            _transport: *mut ::core::ffi::c_void,
            name: *const ::core::ffi::c_char,
        ) -> *mut ::core::ffi::c_void {
            let n = if name.is_null() {
                String::new()
            } else {
                ::core::ffi::CStr::from_ptr(name).to_string_lossy().into_owned()
            };
            let boxed: Box<$t> = Box::new(<$t as $crate::Artefact>::create(&n));
            Box::into_raw(boxed) as *mut ::core::ffi::c_void
        }

        /// # Safety: `node` is a handle returned by `fss_create`.
        #[no_mangle]
        pub unsafe extern "C" fn fss_get_endpoint(
            node: *mut ::core::ffi::c_void,
            name: *const ::core::ffi::c_char,
        ) -> *mut $crate::Endpoint {
            if node.is_null() || name.is_null() {
                return ::core::ptr::null_mut();
            }
            let art = &mut *(node as *mut $t);
            let nm = ::core::ffi::CStr::from_ptr(name).to_string_lossy();
            <$t as $crate::Artefact>::get_endpoint(art, &nm)
        }

        /// # Safety: `node` is a handle returned by `fss_create`.
        #[no_mangle]
        pub unsafe extern "C" fn fss_destroy(node: *mut ::core::ffi::c_void) {
            if !node.is_null() {
                drop(Box::from_raw(node as *mut $t));
            }
        }
    };
}

#[cfg(test)]
mod tests {
    use super::*;

    // The ABI layout must match the C headers exactly (64-bit).
    #[test]
    fn abi_layout() {
        assert_eq!(std::mem::size_of::<Carrier>(), 40);
        assert_eq!(std::mem::size_of::<Endpoint>(), 32);
        // Option<extern "C" fn> must be pointer-sized (null-niche = None).
        assert_eq!(std::mem::size_of::<Option<CarrierFn>>(), std::mem::size_of::<*const c_void>());
    }

    // Validate the endpoint trampoline dispatches to the Rust handler and that
    // the handler mutates the carrier's data region in place — the mechanics an
    // artefact relies on. (Interop with a real transport is proven by the
    // examples; this only exercises the binding's own glue.)
    #[test]
    fn endpoint_receive_dispatches_and_mutates() {
        let mut node = Node::new();
        node.add_endpoint("in", |c: &mut Carrier| {
            let d = unsafe { c.data_mut() };
            for b in d.iter_mut() {
                *b = b.wrapping_mul(2);
            }
            FSS_SEND_OK
        });

        let ep = node.endpoint_ptr("in");
        assert!(!ep.is_null());
        assert!(node.endpoint_ptr("missing").is_null());

        let mut buf: [u8; 4] = [1, 2, 3, 4];
        let mut c = Carrier {
            id: 0,
            data_ptr: buf.as_mut_ptr() as *mut c_void,
            data_size: 4,
            meta_ptr: std::ptr::null_mut(),
            meta_size: 0,
        };

        // Invoke exactly as a transport would: ep.receive(ep.self, &c).
        unsafe {
            let e = &*ep;
            let recv = e.receive.expect("receive installed");
            assert_eq!(recv(e.self_, &mut c), FSS_SEND_OK);
        }
        assert_eq!(buf, [2, 4, 6, 8]);
    }
}
