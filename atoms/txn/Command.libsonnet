{
  qname:          'txn::Command',
  version:        1,
  wire:           'uint .size 4',
  description:    'Operation code.  Read=0 fetches Length32 bytes from Address64 into Data; Write=1 stores Data at Address64; Ignore=2 is a no-op / address-only probe (no data transfer).',
  allowed_values: { Read: 0, Write: 1, Ignore: 2 },
  mutable_by:     'initiator',
  read_by:        'target',
  phase:          'request',
}
