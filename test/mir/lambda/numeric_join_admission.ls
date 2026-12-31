// D7.1.3/S7.9.3: scalar admission keeps each Error arm and reuses the successful arithmetic lane.
fn checked_int(x) int^ { let admitted: int = x; admitted }
fn int_total(x) int^ { let n: int = checked_int(x) + 1; n * 2 }
fn checked_float(x) float^ { let admitted: float = x; admitted }
fn float_total(x) float^ { let n: float = checked_float(x) + 1.0; n * 2.0 }
fn checked_nullable(x) int?^ { let admitted: int? = x; admitted }
fn nullable_total(x) int?^ { let n: int? = checked_nullable(x) + 1; n }
[int_total(20), int_total("bad") is error, float_total(20.0), float_total("bad") is error,
 int_total(int(1.0 / 0.0)), float_total(-0.0), float_total(1.0 / 0.0),
 nullable_total(20), nullable_total(null), nullable_total("bad") is error]
