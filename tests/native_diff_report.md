# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `64d184c938c58f57…`)
- Started: 2026-12-19T17:43:12+08:00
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

**199/199 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 75 | 75 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 48 | 48 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 57 | 57 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **199** | **199** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 14.4 |
| `run/alias2` | pass | 11.0 |
| `run/alias3` | pass | 12.0 |
| `run/basic` | pass | 10.6 |
| `run/bool_array` | pass | 9.4 |
| `run/bool_array_edges` | pass | 19.0 |
| `run/bool_array_full` | pass | 15.2 |
| `run/bool_array_oob_read` | pass | 9.7 |
| `run/bool_array_oob_write` | pass | 9.6 |
| `run/bounded_channel_blocking` | pass | 8.0 |
| `run/bounded_channel_capacity_negative` | pass | 7.3 |
| `run/bounded_channel_capacity_zero` | pass | 7.1 |
| `run/bounded_channel_close_recv_panic` | pass | 42.1 |
| `run/bounded_channel_close_send_panic` | pass | 41.6 |
| `run/bounded_channel_closed_try_send_panic` | pass | 8.6 |
| `run/bounded_channel_multi` | pass | 11.0 |
| `run/bounded_channel_recv_closed_panic` | pass | 8.2 |
| `run/bounded_channel_try_send` | pass | 8.8 |
| `run/closures_loops` | pass | 8.3 |
| `run/collections` | pass | 8.6 |
| `run/concrete_trait_impl` | pass | 7.4 |
| `run/cond_shortcircuit` | pass | 8.2 |
| `run/cond_shortcircuit_panic` | pass | 8.1 |
| `run/const_lambda` | pass | 8.3 |
| `run/control` | pass | 9.7 |
| `run/errors` | pass | 8.7 |
| `run/exit` | pass | 8.2 |
| `run/ffi_demo` | pass | 30.6 |
| `run/filled` | pass | 23.1 |
| `run/flow` | pass | 21.0 |
| `run/functions` | pass | 11.4 |
| `run/generic_enum` | pass | 8.9 |
| `run/generic_enum_static` | pass | 8.3 |
| `run/generic_infer` | pass | 8.8 |
| `run/generic_method_generic_fn` | pass | 9.4 |
| `run/generic_methods` | pass | 9.5 |
| `run/generics` | pass | 9.4 |
| `run/generics_more` | pass | 8.7 |
| `run/higher_order_values` | pass | 9.0 |
| `run/import_main` | pass | 8.3 |
| `run/infer_literals` | pass | 8.5 |
| `run/int_limits` | pass | 8.0 |
| `run/io` | pass | 8.6 |
| `run/json_builtins` | pass | 8.8 |
| `run/large_frame_repro` | pass | 8.5 |
| `run/long_slot_ops` | pass | 8.5 |
| `run/main_int` | pass | 19.9 |
| `run/many_params` | pass | 19.6 |
| `run/many_params_methods` | pass | 21.9 |
| `run/many_params_mixed` | pass | 11.4 |
| `run/map_fn` | pass | 12.0 |
| `run/map_panic_lambda` | pass | 7.3 |
| `run/map_struct` | pass | 8.5 |
| `run/match_guard_panic` | pass | 8.7 |
| `run/match_guards` | pass | 10.2 |
| `run/match_neg` | pass | 8.5 |
| `run/match_or_patterns` | pass | 9.8 |
| `run/misc` | pass | 9.6 |
| `run/more` | pass | 9.2 |
| `run/oom_filled` | pass | 7.1 |
| `run/panic` | pass | 8.6 |
| `run/print_generic` | pass | 8.7 |
| `run/readme_sample` | pass | 8.9 |
| `run/readme_sample2` | pass | 6.5 |
| `run/reduce_fn` | pass | 6.7 |
| `run/slices` | pass | 16.1 |
| `run/sys_builtins` | pass | 57.8 |
| `run/thread_panic` | pass | 13.3 |
| `run/threads` | pass | 17.8 |
| `run/trait_default_methods` | pass | 11.8 |
| `run/traits` | pass | 9.0 |
| `run/traits_generic_more` | pass | 8.8 |
| `run/traits_more` | pass | 8.8 |
| `run/types_order` | pass | 8.1 |
| `run/unbounded_channel_try_send` | pass | 8.1 |
| `probe/array_copy_call` | pass | 8.1 |
| `probe/array_copy_const` | pass | 8.9 |
| `probe/array_copy_index` | pass | 8.5 |
| `probe/array_copy_push` | pass | 8.6 |
| `probe/array_methods_basic` | pass | 17.7 |
| `probe/array_methods_hof` | pass | 16.3 |
| `probe/array_sort_int` | pass | 19.7 |
| `probe/channel_basic` | pass | 17.2 |
| `probe/channel_bounded` | pass | 12.0 |
| `probe/channel_bounded_capacity_panic` | pass | 7.7 |
| `probe/channel_closed_panic` | pass | 6.8 |
| `probe/clock_epoch` | pass | 48.9 |
| `probe/closure_capture_value` | pass | 9.2 |
| `probe/const_lazy_init` | pass | 7.9 |
| `probe/enum_value_semantics` | pass | 8.2 |
| `probe/eprintln_basic` | pass | 8.6 |
| `probe/eval_order_calls` | pass | 8.6 |
| `probe/float_mod` | pass | 8.9 |
| `probe/float_nan_compare` | pass | 10.7 |
| `probe/float_ops` | pass | 33.0 |
| `probe/float_parse` | pass | 19.6 |
| `probe/float_parse_hex` | pass | 12.5 |
| `probe/float_print` | pass | 11.3 |
| `probe/format_nonliteral` | pass | 9.8 |
| `probe/int_bounds` | pass | 10.3 |
| `probe/int_float_convert_nan` | pass | 9.7 |
| `probe/int_float_convert_range` | pass | 11.9 |
| `probe/int_float_convert_valid` | pass | 15.8 |
| `probe/int_parse_invalid_msg` | pass | 7.3 |
| `probe/int_parse_overflow` | pass | 10.5 |
| `probe/int_parse_valid` | pass | 8.6 |
| `probe/int_parse_whitespace` | pass | 8.7 |
| `probe/json_shortest_float` | pass | 11.0 |
| `probe/loop_closed_form` | pass | 9.6 |
| `probe/map_value_semantics` | pass | 10.5 |
| `probe/match_exhaustive` | pass | 16.3 |
| `probe/math_functions` | pass | 16.1 |
| `probe/nested_value_semantics` | pass | 20.0 |
| `probe/option_result_flow` | pass | 15.9 |
| `probe/print_eval_order` | pass | 11.9 |
| `probe/runtime_io_edges` | pass | 22.9 |
| `probe/string_core` | pass | 8.0 |
| `probe/string_iteration` | pass | 8.2 |
| `probe/string_methods` | pass | 8.4 |
| `probe/struct_value_semantics` | pass | 8.3 |
| `probe/thread_panic_join` | pass | 8.4 |
| `probe/threads_shared` | pass | 19.8 |
| `probe/trait_default_dispatch` | pass | 9.6 |
| `native/args` | pass | 8.4 |
| `native/arith` | pass | 9.3 |
| `native/arrays` | pass | 9.4 |
| `native/consts` | pass | 8.5 |
| `native/control` | pass | 7.5 |
| `native/exit_builtin` | pass | 6.2 |
| `native/exit_code` | pass | 7.1 |
| `native/floats` | pass | 13.0 |
| `native/funcs` | pass | 17.7 |
| `native/panic_assert` | pass | 9.9 |
| `native/panic_div` | pass | 8.5 |
| `native/panic_mod` | pass | 9.4 |
| `native/panic_oob` | pass | 8.3 |
| `native/panic_shift` | pass | 6.7 |
| `native/strings` | pass | 8.2 |
| `compile_fail/ambiguous_trait_method` | pass | 4.1 |
| `compile_fail/bool_nonexhaustive` | pass | 3.9 |
| `compile_fail/break_outside_loop` | pass | 3.9 |
| `compile_fail/captured_mutation` | pass | 4.3 |
| `compile_fail/duplicate_function` | pass | 3.9 |
| `compile_fail/duplicate_method` | pass | 4.5 |
| `compile_fail/duplicate_type` | pass | 4.9 |
| `compile_fail/expr_depth_too_deep` | pass | 17.6 |
| `compile_fail/for_over_map` | pass | 3.7 |
| `compile_fail/format_too_few` | pass | 4.1 |
| `compile_fail/format_too_many` | pass | 4.3 |
| `compile_fail/format_unmatched_brace` | pass | 4.4 |
| `compile_fail/function_field_equality` | pass | 4.0 |
| `compile_fail/function_value_mismatch` | pass | 3.9 |
| `compile_fail/generic_impl_bound` | pass | 4.3 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 4.3 |
| `compile_fail/generic_method_unbound` | pass | 4.2 |
| `compile_fail/if_without_else_value` | pass | 4.4 |
| `compile_fail/immutable_assignment` | pass | 3.7 |
| `compile_fail/lambda_return_mismatch` | pass | 4.8 |
| `compile_fail/map_bad_key` | pass | 6.5 |
| `compile_fail/match_after_catchall` | pass | 5.3 |
| `compile_fail/match_guard_after_catchall` | pass | 6.5 |
| `compile_fail/match_guard_nonexhaustive` | pass | 5.7 |
| `compile_fail/match_guard_partial` | pass | 6.5 |
| `compile_fail/match_guard_type` | pass | 5.3 |
| `compile_fail/match_or_nested_binding` | pass | 6.7 |
| `compile_fail/match_or_pattern_bindings` | pass | 6.2 |
| `compile_fail/missing_return` | pass | 4.3 |
| `compile_fail/missing_trait_bound` | pass | 4.7 |
| `compile_fail/mutate_during_iteration` | pass | 4.2 |
| `compile_fail/nested_nonexhaustive` | pass | 4.5 |
| `compile_fail/none_unbound` | pass | 4.3 |
| `compile_fail/nonexhaustive_match` | pass | 4.0 |
| `compile_fail/print_function` | pass | 4.1 |
| `compile_fail/range_outside_for` | pass | 4.0 |
| `compile_fail/recursive_alias` | pass | 3.8 |
| `compile_fail/recursive_struct` | pass | 3.8 |
| `compile_fail/reserved_alias_name` | pass | 4.0 |
| `compile_fail/reserved_struct_name` | pass | 4.7 |
| `compile_fail/reserved_type_param` | pass | 4.9 |
| `compile_fail/return_in_const` | pass | 4.9 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 4.7 |
| `compile_fail/static_via_instance` | pass | 3.8 |
| `compile_fail/trait_bound_not_satisfied` | pass | 3.9 |
| `compile_fail/trait_default_field_access` | pass | 4.7 |
| `compile_fail/trait_default_missing_required` | pass | 4.0 |
| `compile_fail/trait_default_override_mismatch` | pass | 4.4 |
| `compile_fail/trait_impl_duplicate` | pass | 4.3 |
| `compile_fail/trait_missing_method` | pass | 3.8 |
| `compile_fail/trait_signature_mismatch` | pass | 3.5 |
| `compile_fail/try_error_mismatch` | pass | 3.7 |
| `compile_fail/type_mismatch` | pass | 3.7 |
| `compile_fail/unbound_generic` | pass | 4.3 |
| `compile_fail/unknown_field` | pass | 4.4 |
| `compile_fail/unknown_method` | pass | 4.8 |
| `compile_fail/wrong_arg_count` | pass | 4.2 |
| `probe_compile_fail/const_cycle` | pass | 4.2 |
| `probe_compile_fail/for_iter_modify_root` | pass | 4.1 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 4.2 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 4.5 |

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
