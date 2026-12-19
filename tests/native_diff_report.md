# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `21f773092e153357…`)
- Started: 2026-12-19T13:16:54+08:00
- Harness: `python3 tests/native_diff.py --write-report`

## 1. Semantics of this audit

The C++ backend was removed in 0.5.0-dev; the native ARM64 backend is the **only**
backend. This script therefore does **not** build or compare against a C++ reference
implementation. Its oracle is the commit's frozen golden files:

- `tests/run/<name>.hy` vs `.out` / `.exit` / `.err` (golden outputs recorded before
  the custom reference backend was removed);
- `tests/native_probes/<name>.hy` vs `.out` / `.exit` / `.err`;
- `tests/native/<name>.hy` vs `.out` / `.exit` / `.err`;
- `tests/compile_fail/` and `tests/native_probes/compile_fail/` vs `.err` substrings.

It is a frozen-golden regression audit, not a live differential comparison against a
second implementation. A pass means the native-only compiler reproduces the frozen
observable behavior for every selected case.

## 2. Summary

**184/184 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 66 | 66 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 48 | 48 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 51 | 51 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **184** | **184** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 9.6 |
| `run/alias2` | pass | 9.3 |
| `run/alias3` | pass | 15.1 |
| `run/basic` | pass | 15.9 |
| `run/bool_array` | pass | 18.8 |
| `run/bool_array_edges` | pass | 24.8 |
| `run/bool_array_full` | pass | 15.8 |
| `run/bool_array_oob_read` | pass | 10.5 |
| `run/bool_array_oob_write` | pass | 13.7 |
| `run/bounded_channel_blocking` | pass | 19.8 |
| `run/bounded_channel_capacity_negative` | pass | 12.2 |
| `run/bounded_channel_capacity_zero` | pass | 15.6 |
| `run/bounded_channel_close_recv_panic` | pass | 48.3 |
| `run/bounded_channel_close_send_panic` | pass | 44.0 |
| `run/bounded_channel_closed_try_send_panic` | pass | 24.3 |
| `run/bounded_channel_multi` | pass | 21.1 |
| `run/bounded_channel_recv_closed_panic` | pass | 18.9 |
| `run/bounded_channel_try_send` | pass | 19.7 |
| `run/closures_loops` | pass | 23.8 |
| `run/collections` | pass | 15.4 |
| `run/concrete_trait_impl` | pass | 8.4 |
| `run/const_lambda` | pass | 19.4 |
| `run/control` | pass | 21.8 |
| `run/errors` | pass | 9.6 |
| `run/exit` | pass | 9.6 |
| `run/ffi_demo` | pass | 28.4 |
| `run/filled` | pass | 19.1 |
| `run/flow` | pass | 18.8 |
| `run/functions` | pass | 19.0 |
| `run/generic_enum` | pass | 17.9 |
| `run/generic_enum_static` | pass | 15.8 |
| `run/generic_infer` | pass | 16.0 |
| `run/generic_method_generic_fn` | pass | 17.9 |
| `run/generic_methods` | pass | 15.8 |
| `run/generics` | pass | 11.8 |
| `run/generics_more` | pass | 13.4 |
| `run/higher_order_values` | pass | 17.0 |
| `run/import_main` | pass | 19.9 |
| `run/infer_literals` | pass | 14.9 |
| `run/int_limits` | pass | 21.1 |
| `run/io` | pass | 16.0 |
| `run/json_builtins` | pass | 15.6 |
| `run/main_int` | pass | 14.7 |
| `run/many_params` | pass | 17.5 |
| `run/many_params_methods` | pass | 15.9 |
| `run/many_params_mixed` | pass | 16.0 |
| `run/map_fn` | pass | 15.9 |
| `run/map_struct` | pass | 16.1 |
| `run/match_neg` | pass | 15.8 |
| `run/misc` | pass | 16.1 |
| `run/more` | pass | 15.3 |
| `run/panic` | pass | 16.6 |
| `run/print_generic` | pass | 15.9 |
| `run/readme_sample` | pass | 15.5 |
| `run/readme_sample2` | pass | 20.3 |
| `run/reduce_fn` | pass | 17.3 |
| `run/slices` | pass | 18.3 |
| `run/sys_builtins` | pass | 56.8 |
| `run/thread_panic` | pass | 17.5 |
| `run/threads` | pass | 25.5 |
| `run/trait_default_methods` | pass | 22.2 |
| `run/traits` | pass | 17.8 |
| `run/traits_generic_more` | pass | 16.9 |
| `run/traits_more` | pass | 16.9 |
| `run/types_order` | pass | 18.5 |
| `run/unbounded_channel_try_send` | pass | 17.9 |
| `probe/array_copy_call` | pass | 17.9 |
| `probe/array_copy_const` | pass | 16.0 |
| `probe/array_copy_index` | pass | 17.5 |
| `probe/array_copy_push` | pass | 15.8 |
| `probe/array_methods_basic` | pass | 15.9 |
| `probe/array_methods_hof` | pass | 16.4 |
| `probe/array_sort_int` | pass | 18.0 |
| `probe/channel_basic` | pass | 15.6 |
| `probe/channel_bounded` | pass | 24.2 |
| `probe/channel_bounded_capacity_panic` | pass | 16.4 |
| `probe/channel_closed_panic` | pass | 17.6 |
| `probe/clock_epoch` | pass | 57.9 |
| `probe/closure_capture_value` | pass | 18.1 |
| `probe/const_lazy_init` | pass | 14.0 |
| `probe/enum_value_semantics` | pass | 16.0 |
| `probe/eprintln_basic` | pass | 16.1 |
| `probe/eval_order_calls` | pass | 17.5 |
| `probe/float_mod` | pass | 18.3 |
| `probe/float_nan_compare` | pass | 15.9 |
| `probe/float_ops` | pass | 19.7 |
| `probe/float_parse` | pass | 20.0 |
| `probe/float_parse_hex` | pass | 18.6 |
| `probe/float_print` | pass | 17.7 |
| `probe/format_nonliteral` | pass | 15.7 |
| `probe/int_bounds` | pass | 15.9 |
| `probe/int_float_convert_nan` | pass | 18.2 |
| `probe/int_float_convert_range` | pass | 13.9 |
| `probe/int_float_convert_valid` | pass | 15.8 |
| `probe/int_parse_invalid_msg` | pass | 16.1 |
| `probe/int_parse_overflow` | pass | 17.3 |
| `probe/int_parse_valid` | pass | 14.6 |
| `probe/int_parse_whitespace` | pass | 15.9 |
| `probe/json_shortest_float` | pass | 18.6 |
| `probe/loop_closed_form` | pass | 16.6 |
| `probe/map_value_semantics` | pass | 16.5 |
| `probe/match_exhaustive` | pass | 19.7 |
| `probe/math_functions` | pass | 16.2 |
| `probe/nested_value_semantics` | pass | 14.3 |
| `probe/option_result_flow` | pass | 10.2 |
| `probe/print_eval_order` | pass | 9.1 |
| `probe/runtime_io_edges` | pass | 21.9 |
| `probe/string_core` | pass | 10.3 |
| `probe/string_iteration` | pass | 7.9 |
| `probe/string_methods` | pass | 9.8 |
| `probe/struct_value_semantics` | pass | 9.6 |
| `probe/thread_panic_join` | pass | 8.6 |
| `probe/threads_shared` | pass | 17.5 |
| `probe/trait_default_dispatch` | pass | 12.5 |
| `native/args` | pass | 16.1 |
| `native/arith` | pass | 15.7 |
| `native/arrays` | pass | 18.2 |
| `native/consts` | pass | 21.6 |
| `native/control` | pass | 20.0 |
| `native/exit_builtin` | pass | 15.8 |
| `native/exit_code` | pass | 16.4 |
| `native/floats` | pass | 23.5 |
| `native/funcs` | pass | 31.5 |
| `native/panic_assert` | pass | 20.9 |
| `native/panic_div` | pass | 19.8 |
| `native/panic_mod` | pass | 34.9 |
| `native/panic_oob` | pass | 11.3 |
| `native/panic_shift` | pass | 8.4 |
| `native/strings` | pass | 11.1 |
| `compile_fail/ambiguous_trait_method` | pass | 2.9 |
| `compile_fail/bool_nonexhaustive` | pass | 5.4 |
| `compile_fail/break_outside_loop` | pass | 5.0 |
| `compile_fail/captured_mutation` | pass | 7.4 |
| `compile_fail/duplicate_function` | pass | 4.4 |
| `compile_fail/duplicate_method` | pass | 4.6 |
| `compile_fail/duplicate_type` | pass | 7.3 |
| `compile_fail/expr_depth_too_deep` | pass | 26.9 |
| `compile_fail/for_over_map` | pass | 7.0 |
| `compile_fail/format_too_few` | pass | 10.3 |
| `compile_fail/format_too_many` | pass | 6.5 |
| `compile_fail/format_unmatched_brace` | pass | 7.1 |
| `compile_fail/function_field_equality` | pass | 8.0 |
| `compile_fail/function_value_mismatch` | pass | 11.0 |
| `compile_fail/generic_impl_bound` | pass | 5.6 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 7.2 |
| `compile_fail/generic_method_unbound` | pass | 8.0 |
| `compile_fail/if_without_else_value` | pass | 9.7 |
| `compile_fail/immutable_assignment` | pass | 7.1 |
| `compile_fail/lambda_return_mismatch` | pass | 11.2 |
| `compile_fail/map_bad_key` | pass | 12.0 |
| `compile_fail/match_after_catchall` | pass | 7.3 |
| `compile_fail/missing_return` | pass | 11.8 |
| `compile_fail/missing_trait_bound` | pass | 5.0 |
| `compile_fail/mutate_during_iteration` | pass | 11.5 |
| `compile_fail/nested_nonexhaustive` | pass | 8.0 |
| `compile_fail/none_unbound` | pass | 6.3 |
| `compile_fail/nonexhaustive_match` | pass | 6.4 |
| `compile_fail/print_function` | pass | 6.9 |
| `compile_fail/range_outside_for` | pass | 8.1 |
| `compile_fail/recursive_alias` | pass | 12.2 |
| `compile_fail/recursive_struct` | pass | 8.0 |
| `compile_fail/reserved_alias_name` | pass | 8.0 |
| `compile_fail/reserved_struct_name` | pass | 19.8 |
| `compile_fail/reserved_type_param` | pass | 12.6 |
| `compile_fail/return_in_const` | pass | 9.7 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 14.2 |
| `compile_fail/static_via_instance` | pass | 9.9 |
| `compile_fail/trait_bound_not_satisfied` | pass | 11.7 |
| `compile_fail/trait_default_field_access` | pass | 7.3 |
| `compile_fail/trait_default_missing_required` | pass | 7.3 |
| `compile_fail/trait_default_override_mismatch` | pass | 6.8 |
| `compile_fail/trait_impl_duplicate` | pass | 7.4 |
| `compile_fail/trait_missing_method` | pass | 5.1 |
| `compile_fail/trait_signature_mismatch` | pass | 5.9 |
| `compile_fail/try_error_mismatch` | pass | 7.1 |
| `compile_fail/type_mismatch` | pass | 7.8 |
| `compile_fail/unbound_generic` | pass | 10.8 |
| `compile_fail/unknown_field` | pass | 10.3 |
| `compile_fail/unknown_method` | pass | 15.0 |
| `compile_fail/wrong_arg_count` | pass | 6.7 |
| `probe_compile_fail/const_cycle` | pass | 7.9 |
| `probe_compile_fail/for_iter_modify_root` | pass | 12.1 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 10.1 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 8.2 |

## 4. Known limitations at this revision (0.5.0-dev)

The audit covers everything with committed goldens; the following limitations are
known and are **not** represented as failures here:

- FFI is main-thread only; C `float`, structs/enums by value, callbacks, varargs,
  C ABI >8 arguments and data symbols are not bridged; no `__libc_start_main`/atexit/
  C++ static destructors/stdio flush.
- No `dyn Trait`, recursive value types/Box, generic trait methods, async/await, select,
  cancellation or timeouts; runtime bump allocator and 1 MiB thread stacks are not reclaimed.
- TCP listen is IPv4-only; no TLS/DoT/DNS caching/search domains; blocked IO.
- x86-64 Linux has only a standalone encoder/ELF generator (`src/x64.*`) not wired into
  H code generation; x86-64 Windows PE64 is not implemented; the compiler is not self-hosted.
- Array<Bool> is bit-packed (1 bit/element, capacity limit 2^48); general bounds-check
  elimination and an SSA/inlining framework are still pending.
