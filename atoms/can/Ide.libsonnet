{
  qname:          'can::Ide',
  version:        1,
  wire:           'uint .size 1',
  allowed_values: { Standard: 0, Extended: 1 },
  description:    'Identifier extension: Standard=0 (11-bit), Extended=1 (29-bit).',
  mutable_by:     'initiator',
  read_by:        'target',
  phase:          'request',
}
