#include "napi_dyn.h"

#include <windows.h>

extern "C" {

fn_get_undefined p_napi_get_undefined = nullptr;
fn_get_null p_napi_get_null = nullptr;
fn_get_boolean p_napi_get_boolean = nullptr;
fn_create_object p_napi_create_object = nullptr;
fn_create_double p_napi_create_double = nullptr;
fn_create_int32 p_napi_create_int32 = nullptr;
fn_create_uint32 p_napi_create_uint32 = nullptr;
fn_create_int64 p_napi_create_int64 = nullptr;
fn_create_string_utf8 p_napi_create_string_utf8 = nullptr;
fn_create_function p_napi_create_function = nullptr;
fn_create_error p_napi_create_error = nullptr;
fn_typeof p_napi_typeof = nullptr;
fn_get_value_double p_napi_get_value_double = nullptr;
fn_get_value_int32 p_napi_get_value_int32 = nullptr;
fn_get_value_uint32 p_napi_get_value_uint32 = nullptr;
fn_get_value_int64 p_napi_get_value_int64 = nullptr;
fn_get_value_bool p_napi_get_value_bool = nullptr;
fn_get_value_string_utf8 p_napi_get_value_string_utf8 = nullptr;
fn_coerce_to_string p_napi_coerce_to_string = nullptr;
fn_set_named_property p_napi_set_named_property = nullptr;
fn_has_named_property p_napi_has_named_property = nullptr;
fn_get_named_property p_napi_get_named_property = nullptr;
fn_define_properties p_napi_define_properties = nullptr;
fn_is_array p_napi_is_array = nullptr;
fn_get_array_length p_napi_get_array_length = nullptr;
fn_get_element p_napi_get_element = nullptr;
fn_call_function p_napi_call_function = nullptr;
fn_get_cb_info p_napi_get_cb_info = nullptr;
fn_get_new_target p_napi_get_new_target = nullptr;
fn_define_class p_napi_define_class = nullptr;
fn_wrap p_napi_wrap = nullptr;
fn_unwrap p_napi_unwrap = nullptr;
fn_create_reference p_napi_create_reference = nullptr;
fn_delete_reference p_napi_delete_reference = nullptr;
fn_get_reference_value p_napi_get_reference_value = nullptr;
fn_throw_error p_napi_throw_error = nullptr;
fn_is_exception_pending p_napi_is_exception_pending = nullptr;
fn_get_and_clear_last_exception p_napi_get_and_clear_last_exception = nullptr;
fn_create_promise p_napi_create_promise = nullptr;
fn_resolve_deferred p_napi_resolve_deferred = nullptr;
fn_reject_deferred p_napi_reject_deferred = nullptr;
fn_create_threadsafe_function p_napi_create_threadsafe_function = nullptr;
fn_call_threadsafe_function p_napi_call_threadsafe_function = nullptr;
fn_release_threadsafe_function p_napi_release_threadsafe_function = nullptr;
fn_get_version p_napi_get_version = nullptr;

}  // extern "C"

namespace {

FARPROC lookup(void* module, const char* name) {
  if (module == nullptr) return nullptr;
  return GetProcAddress(static_cast<HMODULE>(module), name);
}

}  // namespace

bool napi_dyn_load(void* module_handle, const char** missing) {
  void* host = module_handle != nullptr ? module_handle : static_cast<void*>(GetModuleHandleW(nullptr));

#define LOAD_ONE(name)                                                       \
  do {                                                                       \
    p_##name = reinterpret_cast<decltype(p_##name)>(lookup(host, #name));    \
    if (p_##name == nullptr) {                                               \
      if (missing != nullptr) *missing = #name;                              \
      return false;                                                          \
    }                                                                        \
  } while (0)

  LOAD_ONE(napi_get_undefined);
  LOAD_ONE(napi_get_null);
  LOAD_ONE(napi_get_boolean);
  LOAD_ONE(napi_create_object);
  LOAD_ONE(napi_create_double);
  LOAD_ONE(napi_create_int32);
  LOAD_ONE(napi_create_uint32);
  LOAD_ONE(napi_create_int64);
  LOAD_ONE(napi_create_string_utf8);
  LOAD_ONE(napi_create_function);
  LOAD_ONE(napi_create_error);
  LOAD_ONE(napi_typeof);
  LOAD_ONE(napi_get_value_double);
  LOAD_ONE(napi_get_value_int32);
  LOAD_ONE(napi_get_value_uint32);
  LOAD_ONE(napi_get_value_int64);
  LOAD_ONE(napi_get_value_bool);
  LOAD_ONE(napi_get_value_string_utf8);
  LOAD_ONE(napi_coerce_to_string);
  LOAD_ONE(napi_set_named_property);
  LOAD_ONE(napi_has_named_property);
  LOAD_ONE(napi_get_named_property);
  LOAD_ONE(napi_define_properties);
  LOAD_ONE(napi_is_array);
  LOAD_ONE(napi_get_array_length);
  LOAD_ONE(napi_get_element);
  LOAD_ONE(napi_call_function);
  LOAD_ONE(napi_get_cb_info);
  LOAD_ONE(napi_get_new_target);
  LOAD_ONE(napi_define_class);
  LOAD_ONE(napi_wrap);
  LOAD_ONE(napi_unwrap);
  LOAD_ONE(napi_create_reference);
  LOAD_ONE(napi_delete_reference);
  LOAD_ONE(napi_get_reference_value);
  LOAD_ONE(napi_throw_error);
  LOAD_ONE(napi_is_exception_pending);
  LOAD_ONE(napi_get_and_clear_last_exception);
  LOAD_ONE(napi_create_promise);
  LOAD_ONE(napi_resolve_deferred);
  LOAD_ONE(napi_reject_deferred);
  LOAD_ONE(napi_create_threadsafe_function);
  LOAD_ONE(napi_call_threadsafe_function);
  LOAD_ONE(napi_release_threadsafe_function);
  LOAD_ONE(napi_get_version);

#undef LOAD_ONE
  return true;
}