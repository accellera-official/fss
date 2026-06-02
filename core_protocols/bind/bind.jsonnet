// fss::bind control carrier — deliver per-bind peer information.
//
// Spec:           docs/design/binding-and-phases.md
// Atom registry:  atoms/bind/
//
// Delivered by transport.bind() to each endpoint's receive callback.
// Increment 1: mechanism only — payload unused until increment 2.
//
// Layout:
//   offset 0, size 8  — bind::AnnouncedId  (sender's data-path carrier id)
//   offset 8, size 64 — bind::PeerLocator  (transport-relative peer name)
//
// PeerLocator uses wire 'tstr' with a fixed byte_size of 64: a null-
// terminated UTF-8 string occupying exactly 64 bytes in the data region
// (NUL-padded), matching the FSS tstr flat-layout profile where a fixed
// byte_size is required.

local bind = import '../../atoms/bind.libsonnet';
local core = import '../../atoms/core.libsonnet';

{
  name: 'fss::bind',
  atoms: [
    // The sender's announced data-path carrier id.
    { atom: bind.AnnouncedId, byte_offset: 0 },

    // The transport-relative locator of the peer endpoint.
    { atom: bind.PeerLocator, byte_offset: 8, byte_size: 64 },

    // Extension hook (sub-meta): no data-region bytes.
    { atom: core.Extensions },
  ],
}
