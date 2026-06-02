{
  qname:       'txn::Address64',
  version:     1,
  wire:        'uint .size 8',
  description: 'Target physical address.  Up to 64 bits; consumers MUST validate range for narrower buses.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
