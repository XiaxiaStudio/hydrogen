# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `772d2d04525d9746…`)
- Started: 2026-12-19T17:55:01+08:00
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

**214/214 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 76 | 76 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 68 | 68 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **214** | **214** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 23.8 |
| `run/alias2` | pass | 20.0 |
| `run/alias3` | pass | 17.0 |
| `run/basic` | pass | 19.0 |
| `run/bool_array` | pass | 27.7 |
| `run/bool_array_edges` | pass | 19.9 |
| `run/bool_array_full` | pass | 20.7 |
| `run/bool_array_oob_read` | pass | 11.6 |
| `run/bool_array_oob_write` | pass | 15.9 |
| `run/bounded_channel_blocking` | pass | 15.5 |
| `run/bounded_channel_capacity_negative` | pass | 17.9 |
| `run/bounded_channel_capacity_zero` | pass | 22.7 |
| `run/bounded_channel_close_recv_panic` | pass | 36.4 |
| `run/bounded_channel_close_send_panic` | pass | 43.4 |
| `run/bounded_channel_closed_try_send_panic` | pass | 16.0 |
| `run/bounded_channel_multi` | pass | 21.2 |
| `run/bounded_channel_recv_closed_panic` | pass | 26.4 |
| `run/bounded_channel_try_send` | pass | 16.0 |
| `run/closures_loops` | pass | 23.9 |
| `run/collections` | pass | 23.6 |
| `run/concrete_trait_impl` | pass | 16.2 |
| `run/cond_shortcircuit` | pass | 20.5 |
| `run/cond_shortcircuit_panic` | pass | 19.2 |
| `run/const_lambda` | pass | 15.9 |
| `run/control` | pass | 27.8 |
| `run/errors` | pass | 16.2 |
| `run/exit` | pass | 16.0 |
| `run/ffi_demo` | pass | 40.5 |
| `run/filled` | pass | 15.6 |
| `run/flow` | pass | 16.0 |
| `run/functions` | pass | 23.8 |
| `run/generic_enum` | pass | 20.0 |
| `run/generic_enum_static` | pass | 16.5 |
| `run/generic_infer` | pass | 23.6 |
| `run/generic_method_generic_fn` | pass | 27.4 |
| `run/generic_methods` | pass | 20.1 |
| `run/generics` | pass | 26.6 |
| `run/generics_more` | pass | 17.6 |
| `run/higher_order_values` | pass | 15.6 |
| `run/if_let` | pass | 27.3 |
| `run/import_main` | pass | 20.8 |
| `run/infer_literals` | pass | 20.0 |
| `run/int_limits` | pass | 19.9 |
| `run/io` | pass | 20.2 |
| `run/json_builtins` | pass | 23.9 |
| `run/large_frame_repro` | pass | 27.6 |
| `run/long_slot_ops` | pass | 24.0 |
| `run/main_int` | pass | 20.1 |
| `run/many_params` | pass | 19.7 |
| `run/many_params_methods` | pass | 15.9 |
| `run/many_params_mixed` | pass | 20.1 |
| `run/map_fn` | pass | 27.3 |
| `run/map_struct` | pass | 16.7 |
| `run/match_guard_panic` | pass | 15.3 |
| `run/match_guards` | pass | 24.5 |
| `run/match_neg` | pass | 24.1 |
| `run/match_or_patterns` | pass | 31.3 |
| `run/misc` | pass | 16.5 |
| `run/more` | pass | 15.9 |
| `run/oom_filled` | pass | 16.2 |
| `run/panic` | pass | 15.8 |
| `run/print_generic` | pass | 15.9 |
| `run/readme_sample` | pass | 16.0 |
| `run/readme_sample2` | pass | 19.9 |
| `run/reduce_fn` | pass | 15.9 |
| `run/slices` | pass | 16.1 |
| `run/sys_builtins` | pass | 68.0 |
| `run/thread_panic` | pass | 24.4 |
| `run/threads` | pass | 35.1 |
| `run/trait_default_methods` | pass | 24.1 |
| `run/traits` | pass | 23.6 |
| `run/traits_generic_more` | pass | 20.2 |
| `run/traits_more` | pass | 16.2 |
| `run/types_order` | pass | 20.1 |
| `run/unbounded_channel_try_send` | pass | 17.5 |
| `run/while_let` | pass | 22.3 |
| `probe/array_copy_call` | pass | 15.8 |
| `probe/array_copy_const` | pass | 16.0 |
| `probe/array_copy_index` | pass | 24.0 |
| `probe/array_copy_push` | pass | 18.5 |
| `probe/array_methods_basic` | pass | 17.1 |
| `probe/array_methods_hof` | pass | 20.0 |
| `probe/array_sort_int` | pass | 19.9 |
| `probe/channel_basic` | pass | 19.2 |
| `probe/channel_bounded` | pass | 20.6 |
| `probe/channel_bounded_capacity_panic` | pass | 15.0 |
| `probe/channel_closed_panic` | pass | 21.3 |
| `probe/clock_epoch` | pass | 56.2 |
| `probe/closure_capture_value` | pass | 23.4 |
| `probe/const_lazy_init` | pass | 16.0 |
| `probe/enum_value_semantics` | pass | 20.1 |
| `probe/eprintln_basic` | pass | 23.4 |
| `probe/eval_order_calls` | pass | 24.4 |
| `probe/float_mod` | pass | 16.0 |
| `probe/float_nan_compare` | pass | 16.0 |
| `probe/float_ops` | pass | 24.0 |
| `probe/float_parse` | pass | 19.7 |
| `probe/float_parse_hex` | pass | 16.1 |
| `probe/float_print` | pass | 19.8 |
| `probe/format_nonliteral` | pass | 16.0 |
| `probe/if_let_panic` | pass | 20.1 |
| `probe/if_let_probe` | pass | 15.8 |
| `probe/int_bounds` | pass | 20.1 |
| `probe/int_float_convert_nan` | pass | 16.1 |
| `probe/int_float_convert_range` | pass | 19.7 |
| `probe/int_float_convert_valid` | pass | 16.0 |
| `probe/int_parse_invalid_msg` | pass | 16.6 |
| `probe/int_parse_overflow` | pass | 19.4 |
| `probe/int_parse_valid` | pass | 15.8 |
| `probe/int_parse_whitespace` | pass | 16.0 |
| `probe/json_shortest_float` | pass | 21.0 |
| `probe/loop_closed_form` | pass | 18.8 |
| `probe/map_value_semantics` | pass | 16.1 |
| `probe/match_exhaustive` | pass | 19.8 |
| `probe/math_functions` | pass | 16.2 |
| `probe/nested_value_semantics` | pass | 15.9 |
| `probe/option_result_flow` | pass | 17.6 |
| `probe/print_eval_order` | pass | 18.4 |
| `probe/runtime_io_edges` | pass | 55.2 |
| `probe/string_core` | pass | 16.6 |
| `probe/string_iteration` | pass | 19.8 |
| `probe/string_methods` | pass | 16.1 |
| `probe/struct_value_semantics` | pass | 15.9 |
| `probe/thread_panic_join` | pass | 20.0 |
| `probe/threads_shared` | pass | 27.8 |
| `probe/trait_default_dispatch` | pass | 16.1 |
| `probe/while_let_probe` | pass | 20.0 |
| `native/args` | pass | 16.1 |
| `native/arith` | pass | 15.9 |
| `native/arrays` | pass | 15.9 |
| `native/consts` | pass | 15.9 |
| `native/control` | pass | 19.9 |
| `native/exit_builtin` | pass | 16.0 |
| `native/exit_code` | pass | 16.0 |
| `native/floats` | pass | 15.9 |
| `native/funcs` | pass | 16.4 |
| `native/panic_assert` | pass | 15.6 |
| `native/panic_div` | pass | 19.9 |
| `native/panic_mod` | pass | 16.1 |
| `native/panic_oob` | pass | 20.0 |
| `native/panic_shift` | pass | 19.7 |
| `native/strings` | pass | 15.9 |
| `compile_fail/ambiguous_trait_method` | pass | 5.9 |
| `compile_fail/bool_nonexhaustive` | pass | 13.0 |
| `compile_fail/break_outside_loop` | pass | 9.4 |
| `compile_fail/captured_mutation` | pass | 8.9 |
| `compile_fail/duplicate_function` | pass | 8.3 |
| `compile_fail/duplicate_method` | pass | 7.6 |
| `compile_fail/duplicate_type` | pass | 7.3 |
| `compile_fail/expr_depth_too_deep` | pass | 35.4 |
| `compile_fail/for_over_map` | pass | 7.4 |
| `compile_fail/format_too_few` | pass | 6.2 |
| `compile_fail/format_too_many` | pass | 13.5 |
| `compile_fail/format_unmatched_brace` | pass | 6.4 |
| `compile_fail/function_field_equality` | pass | 13.0 |
| `compile_fail/function_value_mismatch` | pass | 9.5 |
| `compile_fail/generic_impl_bound` | pass | 12.9 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 8.9 |
| `compile_fail/generic_method_unbound` | pass | 11.0 |
| `compile_fail/if_let_binding_scope` | pass | 12.0 |
| `compile_fail/if_let_else_binding_scope` | pass | 7.6 |
| `compile_fail/if_let_never_scrutinee` | pass | 12.1 |
| `compile_fail/if_let_no_else_value` | pass | 6.9 |
| `compile_fail/if_let_or_pattern_binding` | pass | 14.8 |
| `compile_fail/if_let_pattern_mismatch` | pass | 4.5 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 4.3 |
| `compile_fail/if_let_type_mismatch` | pass | 6.1 |
| `compile_fail/if_without_else_value` | pass | 8.0 |
| `compile_fail/immutable_assignment` | pass | 11.0 |
| `compile_fail/lambda_return_mismatch` | pass | 6.4 |
| `compile_fail/map_bad_key` | pass | 6.3 |
| `compile_fail/match_after_catchall` | pass | 11.5 |
| `compile_fail/match_guard_after_catchall` | pass | 7.5 |
| `compile_fail/match_guard_nonexhaustive` | pass | 8.0 |
| `compile_fail/match_guard_partial` | pass | 6.4 |
| `compile_fail/match_guard_type` | pass | 6.1 |
| `compile_fail/match_or_nested_binding` | pass | 7.4 |
| `compile_fail/match_or_pattern_bindings` | pass | 7.9 |
| `compile_fail/missing_return` | pass | 8.3 |
| `compile_fail/missing_trait_bound` | pass | 7.7 |
| `compile_fail/mutate_during_iteration` | pass | 8.0 |
| `compile_fail/nested_nonexhaustive` | pass | 7.9 |
| `compile_fail/none_unbound` | pass | 7.9 |
| `compile_fail/nonexhaustive_match` | pass | 7.9 |
| `compile_fail/print_function` | pass | 7.8 |
| `compile_fail/range_outside_for` | pass | 6.4 |
| `compile_fail/recursive_alias` | pass | 4.3 |
| `compile_fail/recursive_struct` | pass | 6.0 |
| `compile_fail/reserved_alias_name` | pass | 7.1 |
| `compile_fail/reserved_struct_name` | pass | 8.0 |
| `compile_fail/reserved_type_param` | pass | 6.6 |
| `compile_fail/return_in_const` | pass | 6.2 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 7.1 |
| `compile_fail/static_via_instance` | pass | 8.2 |
| `compile_fail/trait_bound_not_satisfied` | pass | 12.4 |
| `compile_fail/trait_default_field_access` | pass | 13.2 |
| `compile_fail/trait_default_missing_required` | pass | 7.1 |
| `compile_fail/trait_default_override_mismatch` | pass | 11.6 |
| `compile_fail/trait_impl_duplicate` | pass | 11.6 |
| `compile_fail/trait_missing_method` | pass | 12.5 |
| `compile_fail/trait_signature_mismatch` | pass | 11.3 |
| `compile_fail/try_error_mismatch` | pass | 7.8 |
| `compile_fail/type_mismatch` | pass | 7.9 |
| `compile_fail/unbound_generic` | pass | 10.3 |
| `compile_fail/unknown_field` | pass | 6.6 |
| `compile_fail/unknown_method` | pass | 11.2 |
| `compile_fail/while_let_binding_scope` | pass | 10.6 |
| `compile_fail/while_let_body_type` | pass | 7.1 |
| `compile_fail/while_let_pattern_mismatch` | pass | 6.8 |
| `compile_fail/wrong_arg_count` | pass | 11.3 |
| `probe_compile_fail/const_cycle` | pass | 7.8 |
| `probe_compile_fail/for_iter_modify_root` | pass | 7.7 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 7.7 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 6.1 |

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
