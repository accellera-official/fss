{
  qname:       'txn::Length32',
  version:     1,
  wire:        'uint .size 4',
  description: 'Number of bytes in txn::Data.  Up to 4 GiB.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
