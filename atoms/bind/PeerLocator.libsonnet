{
  qname:       'bind::PeerLocator',
  version:     1,
  wire:        'tstr',
  description: 'Transport-relative hierarchical name of the peer endpoint (slash-separated; Zenoh-key-compatible).  Written by the transport; read by the receiving artefact.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'bind',
}
