#pragma once
#include "lambda/core/api.h"

struct JsPerformanceState;
JsPerformanceState* js_performance_resources();
Item js_install_performance(Item global);
Item js_host_illegal_constructor(void);
bool js_resolve_lazy_global_impl(Item object, Item key, Item* out_value, bool read_requested);
Item* js_intrinsic_prototype_slot(int class_id);
extern "C" Item js_get_intl_object_value(void);
Item js_install_url_constructor(Item global);
extern "C" Item js_global_url_search_params_new(Item init);
Item js_decompression_stream_new(Item format);
