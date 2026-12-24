// Finite scalar check shared by fields, noise and L-systems without importing chart code.
pub fn finite(v) bool^ => v is number and not (v is complex) and float(v) - float(v) == 0.0
