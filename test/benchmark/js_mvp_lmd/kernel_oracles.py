"""Shared scalar result oracles for the checked JS kernels."""

OBJECTS = {'object_fields': 125000750000, 'object_growth': 1990000,
    'object_retype': 4999950000, 'object_delete': 200030000,
    'map_lookup': 120000000, 'map_iteration': 200000000}
RUN = {'numeric': 1249999987500000, 'dense_array': 781246875000,
            'calls': 676500, 'strings': 10000000}

# Select these explicitly so historical default portfolios stay comparable.
INTERPRETER = {'lexical_calls': 10000000000, 'loop_control': 93749937500,
               'generator_calls': 16048000}
