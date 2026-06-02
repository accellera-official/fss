{
  qname:       'txn::ByteEnableLength',
  version:     1,
  wire:        'uint .size 4',
  description: 'Number of bytes in txn::ByteEnable; 0 means no byte-enable mask.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
