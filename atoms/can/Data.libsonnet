{
  qname:       'can::Data',
  version:     1,
  wire:        'bstr',
  description: 'Frame payload; classic CAN is up to 8 bytes, of which can::DataLength are valid.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
