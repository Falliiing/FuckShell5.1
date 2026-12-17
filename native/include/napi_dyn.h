// Minimal dynamic Node-API binding for the FuckShell5.1 native core.
//
// The addon does not link against any Node import library: like the Rust
// addon shipped with dsh-claude-code, it resolves the stable N-API entry
// points from the host executable at load time. This keeps one .node binary
// loadable by any Node >= 22 (N-API version 8) without a node.lib.
#ifndef FUCKSHELL51_NAPI_DYN_H_
#define FUCKSHELL51_NAPI_DYN_H_

#include "js_native_api_types.h"
#include "node_api_types.h"

#ifndef NAPI_AUTO_LENGTH
#define NAPI_AUTO_LENGTH SIZE_MAX
#endif

extern "C" {

// Module entry points exported by this addon (resolved by Node's loader).
typedef napi_value(NAPI_CDECL* fn_register_module)(napi_env env, napi_value exports);
typedef int32_t(NAPI_CDECL* fn_get_api_version)(void);

// --- N-API function pointer table -----------------------------------------
typedef napi_status(NAPI_CDECL* fn_get_undefined)(napi_env, napi_value*);
typedef napi_status(NAPI_CDECL* fn_get_null)(napi_env, napi_value*);
typedef napi_status(NAPI_CDECL* fn_get_boolean)(napi_env, bool, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_object)(napi_env, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_double)(napi_env, double, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_int32)(napi_env, int32_t, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_uint32)(napi_env, uint32_t, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_int64)(napi_env, int64_t, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_string_utf8)(napi_env, const char*, size_t, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_function)(napi_env, const char*, size_t, napi_callback, void*, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_error)(napi_env, napi_value, napi_value, napi_value*);
typedef napi_status(NAPI_CDECL* fn_typeof)(napi_env, napi_value, napi_valuetype*);
typedef napi_status(NAPI_CDECL* fn_get_value_double)(napi_env, napi_value, double*);
typedef napi_status(NAPI_CDECL* fn_get_value_int32)(napi_env, napi_value, int32_t*);
typedef napi_status(NAPI_CDECL* fn_get_value_uint32)(napi_env, napi_value, uint32_t*);
typedef napi_status(NAPI_CDECL* fn_get_value_int64)(napi_env, napi_value, int64_t*);
typedef napi_status(NAPI_CDECL* fn_get_value_bool)(napi_env, napi_value, bool*);
typedef napi_status(NAPI_CDECL* fn_get_value_string_utf8)(napi_env, napi_value, char*, size_t, size_t*);
typedef napi_status(NAPI_CDECL* fn_coerce_to_string)(napi_env, napi_value, napi_value*);
typedef napi_status(NAPI_CDECL* fn_set_named_property)(napi_env, napi_value, const char*, napi_value);
typedef napi_status(NAPI_CDECL* fn_has_named_property)(napi_env, napi_value, const char*, bool*);
typedef napi_status(NAPI_CDECL* fn_get_named_property)(napi_env, napi_value, const char*, napi_value*);
typedef napi_status(NAPI_CDECL* fn_define_properties)(napi_env, napi_value, size_t, const napi_property_descriptor*);
typedef napi_status(NAPI_CDECL* fn_is_array)(napi_env, napi_value, bool*);
typedef napi_status(NAPI_CDECL* fn_get_array_length)(napi_env, napi_value, uint32_t*);
typedef napi_status(NAPI_CDECL* fn_get_element)(napi_env, napi_value, uint32_t, napi_value*);
typedef napi_status(NAPI_CDECL* fn_call_function)(napi_env, napi_value, napi_value, size_t, const napi_value*, napi_value*);
typedef napi_status(NAPI_CDECL* fn_get_cb_info)(napi_env, napi_callback_info, size_t*, napi_value*, napi_value*, void**);
typedef napi_status(NAPI_CDECL* fn_get_new_target)(napi_env, napi_callback_info, napi_value*);
typedef napi_status(NAPI_CDECL* fn_define_class)(napi_env, const char*, size_t, napi_callback, void*, size_t,
                                                const napi_property_descriptor*, napi_value*);
typedef napi_status(NAPI_CDECL* fn_wrap)(napi_env, napi_value, void*, napi_finalize, void*, napi_ref*);
typedef napi_status(NAPI_CDECL* fn_unwrap)(napi_env, napi_value, void**);
typedef napi_status(NAPI_CDECL* fn_create_reference)(napi_env, napi_value, uint32_t, napi_ref*);
typedef napi_status(NAPI_CDECL* fn_delete_reference)(napi_env, napi_ref);
typedef napi_status(NAPI_CDECL* fn_get_reference_value)(napi_env, napi_ref, napi_value*);
typedef napi_status(NAPI_CDECL* fn_throw_error)(napi_env, const char*, const char*);
typedef napi_status(NAPI_CDECL* fn_is_exception_pending)(napi_env, bool*);
typedef napi_status(NAPI_CDECL* fn_get_and_clear_last_exception)(napi_env, napi_value*);
typedef napi_status(NAPI_CDECL* fn_create_promise)(napi_env, napi_deferred*, napi_value*);
typedef napi_status(NAPI_CDECL* fn_resolve_deferred)(napi_env, napi_deferred, napi_value);
typedef napi_status(NAPI_CDECL* fn_reject_deferred)(napi_env, napi_deferred, napi_value);
typedef napi_status(NAPI_CDECL* fn_create_threadsafe_function)(
    napi_env, napi_value, napi_value, napi_value, size_t, size_t, void*, napi_finalize, void*,
    napi_threadsafe_function_call_js, napi_threadsafe_function*);
typedef napi_status(NAPI_CDECL* fn_call_threadsafe_function)(napi_threadsafe_function, void*,
                                                             napi_threadsafe_function_call_mode);
typedef napi_status(NAPI_CDECL* fn_release_threadsafe_function)(napi_threadsafe_function,
                                                              napi_threadsafe_function_release_mode);
typedef napi_status(NAPI_CDECL* fn_get_version)(napi_env, uint32_t*);

extern fn_get_undefined p_napi_get_undefined;
extern fn_get_null p_napi_get_null;
extern fn_get_boolean p_napi_get_boolean;
extern fn_create_object p_napi_create_object;
extern fn_create_double p_napi_create_double;
extern fn_create_int32 p_napi_create_int32;
extern fn_create_uint32 p_napi_create_uint32;
extern fn_create_int64 p_napi_create_int64;
extern fn_create_string_utf8 p_napi_create_string_utf8;
extern fn_create_function p_napi_create_function;
extern fn_create_error p_napi_create_error;
extern fn_typeof p_napi_typeof;
extern fn_get_value_double p_napi_get_value_double;
extern fn_get_value_int32 p_napi_get_value_int32;
extern fn_get_value_uint32 p_napi_get_value_uint32;
extern fn_get_value_int64 p_napi_get_value_int64;
extern fn_get_value_bool p_napi_get_value_bool;
extern fn_get_value_string_utf8 p_napi_get_value_string_utf8;
extern fn_coerce_to_string p_napi_coerce_to_string;
extern fn_set_named_property p_napi_set_named_property;
extern fn_has_named_property p_napi_has_named_property;
extern fn_get_named_property p_napi_get_named_property;
extern fn_define_properties p_napi_define_properties;
extern fn_is_array p_napi_is_array;
extern fn_get_array_length p_napi_get_array_length;
extern fn_get_element p_napi_get_element;
extern fn_call_function p_napi_call_function;
extern fn_get_cb_info p_napi_get_cb_info;
extern fn_get_new_target p_napi_get_new_target;
extern fn_define_class p_napi_define_class;
extern fn_wrap p_napi_wrap;
extern fn_unwrap p_napi_unwrap;
extern fn_create_reference p_napi_create_reference;
extern fn_delete_reference p_napi_delete_reference;
extern fn_get_reference_value p_napi_get_reference_value;
extern fn_throw_error p_napi_throw_error;
extern fn_is_exception_pending p_napi_is_exception_pending;
extern fn_get_and_clear_last_exception p_napi_get_and_clear_last_exception;
extern fn_create_promise p_napi_create_promise;
extern fn_resolve_deferred p_napi_resolve_deferred;
extern fn_reject_deferred p_napi_reject_deferred;
extern fn_create_threadsafe_function p_napi_create_threadsafe_function;
extern fn_call_threadsafe_function p_napi_call_threadsafe_function;
extern fn_release_threadsafe_function p_napi_release_threadsafe_function;
extern fn_get_version p_napi_get_version;

}  // extern "C"

// Code written below uses the standard N-API names; they map to the table.
#define napi_get_undefined p_napi_get_undefined
#define napi_get_null p_napi_get_null
#define napi_get_boolean p_napi_get_boolean
#define napi_create_object p_napi_create_object
#define napi_create_double p_napi_create_double
#define napi_create_int32 p_napi_create_int32
#define napi_create_uint32 p_napi_create_uint32
#define napi_create_int64 p_napi_create_int64
#define napi_create_string_utf8 p_napi_create_string_utf8
#define napi_create_function p_napi_create_function
#define napi_create_error p_napi_create_error
#define napi_typeof p_napi_typeof
#define napi_get_value_double p_napi_get_value_double
#define napi_get_value_int32 p_napi_get_value_int32
#define napi_get_value_uint32 p_napi_get_value_uint32
#define napi_get_value_int64 p_napi_get_value_int64
#define napi_get_value_bool p_napi_get_value_bool
#define napi_get_value_string_utf8 p_napi_get_value_string_utf8
#define napi_coerce_to_string p_napi_coerce_to_string
#define napi_set_named_property p_napi_set_named_property
#define napi_has_named_property p_napi_has_named_property
#define napi_get_named_property p_napi_get_named_property
#define napi_define_properties p_napi_define_properties
#define napi_is_array p_napi_is_array
#define napi_get_array_length p_napi_get_array_length
#define napi_get_element p_napi_get_element
#define napi_call_function p_napi_call_function
#define napi_get_cb_info p_napi_get_cb_info
#define napi_get_new_target p_napi_get_new_target
#define napi_define_class p_napi_define_class
#define napi_wrap p_napi_wrap
#define napi_unwrap p_napi_unwrap
#define napi_create_reference p_napi_create_reference
#define napi_delete_reference p_napi_delete_reference
#define napi_get_reference_value p_napi_get_reference_value
#define napi_throw_error p_napi_throw_error
#define napi_is_exception_pending p_napi_is_exception_pending
#define napi_get_and_clear_last_exception p_napi_get_and_clear_last_exception
#define napi_create_promise p_napi_create_promise
#define napi_resolve_deferred p_napi_resolve_deferred
#define napi_reject_deferred p_napi_reject_deferred
#define napi_create_threadsafe_function p_napi_create_threadsafe_function
#define napi_call_threadsafe_function p_napi_call_threadsafe_function
#define napi_release_threadsafe_function p_napi_release_threadsafe_function
#define napi_get_version p_napi_get_version

// Loads every entry point above from the host process. Returns false and fills
// `missing` with the first symbol that could not be resolved.
bool napi_dyn_load(void* module_handle, const char** missing);

#endif  // FUCKSHELL51_NAPI_DYN_H_