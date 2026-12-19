# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `e9f8de0ab8041062…`)
- Started: 2026-12-19T21:24:24+08:00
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

**266/266 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 86 | 86 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 110 | 110 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **266** | **266** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 5.0 |
| `run/alias2` | pass | 4.8 |
| `run/alias3` | pass | 4.8 |
| `run/basic` | pass | 4.9 |
| `run/bool_array` | pass | 5.2 |
| `run/bool_array_edges` | pass | 10.0 |
| `run/bool_array_full` | pass | 9.3 |
| `run/bool_array_oob_read` | pass | 4.7 |
| `run/bool_array_oob_write` | pass | 4.7 |
| `run/bounded_channel_blocking` | pass | 5.3 |
| `run/bounded_channel_capacity_negative` | pass | 4.9 |
| `run/bounded_channel_capacity_zero` | pass | 4.8 |
| `run/bounded_channel_close_recv_panic` | pass | 25.4 |
| `run/bounded_channel_close_send_panic` | pass | 29.5 |
| `run/bounded_channel_closed_try_send_panic` | pass | 5.7 |
| `run/bounded_channel_multi` | pass | 7.0 |
| `run/bounded_channel_recv_closed_panic` | pass | 4.8 |
| `run/bounded_channel_try_send` | pass | 5.3 |
| `run/box_recursive_lists` | pass | 6.5 |
| `run/box_recursive_trees` | pass | 6.4 |
| `run/box_value_semantics` | pass | 7.4 |
| `run/closures_loops` | pass | 5.2 |
| `run/collections` | pass | 5.7 |
| `run/concrete_trait_impl` | pass | 4.9 |
| `run/cond_shortcircuit` | pass | 5.1 |
| `run/cond_shortcircuit_panic` | pass | 5.5 |
| `run/const_lambda` | pass | 5.5 |
| `run/control` | pass | 6.9 |
| `run/dyn_trait_advanced` | pass | 8.0 |
| `run/dyn_trait_basic` | pass | 8.0 |
| `run/dyn_trait_eq_panic` | pass | 5.1 |
| `run/dyn_trait_value_semantics` | pass | 6.8 |
| `run/errors` | pass | 6.6 |
| `run/exit` | pass | 7.5 |
| `run/ffi_demo` | pass | 19.2 |
| `run/filled` | pass | 5.2 |
| `run/flow` | pass | 5.4 |
| `run/functions` | pass | 5.7 |
| `run/generic_enum` | pass | 5.6 |
| `run/generic_enum_static` | pass | 8.3 |
| `run/generic_infer` | pass | 9.6 |
| `run/generic_method_generic_fn` | pass | 10.1 |
| `run/generic_methods` | pass | 10.1 |
| `run/generics` | pass | 15.6 |
| `run/generics_more` | pass | 19.3 |
| `run/higher_order_values` | pass | 15.1 |
| `run/if_let` | pass | 15.5 |
| `run/import_main` | pass | 12.8 |
| `run/infer_literals` | pass | 10.7 |
| `run/int_limits` | pass | 10.7 |
| `run/io` | pass | 10.2 |
| `run/json_builtins` | pass | 11.8 |
| `run/large_frame_repro` | pass | 10.0 |
| `run/long_slot_ops` | pass | 9.0 |
| `run/main_int` | pass | 8.8 |
| `run/many_params` | pass | 11.7 |
| `run/many_params_methods` | pass | 10.6 |
| `run/many_params_mixed` | pass | 10.0 |
| `run/map_fn` | pass | 8.7 |
| `run/map_panic_lambda` | pass | 8.9 |
| `run/map_struct` | pass | 9.2 |
| `run/match_guard_panic` | pass | 8.9 |
| `run/match_guards` | pass | 9.9 |
| `run/match_neg` | pass | 17.9 |
| `run/match_or_patterns` | pass | 20.0 |
| `run/match_range_patterns` | pass | 16.0 |
| `run/match_struct_patterns` | pass | 13.2 |
| `run/misc` | pass | 11.8 |
| `run/more` | pass | 12.2 |
| `run/oom_filled` | pass | 18.5 |
| `run/panic` | pass | 6.9 |
| `run/print_generic` | pass | 8.9 |
| `run/readme_sample` | pass | 9.4 |
| `run/readme_sample2` | pass | 5.0 |
| `run/reduce_fn` | pass | 5.0 |
| `run/slices` | pass | 5.2 |
| `run/sys_builtins` | pass | 37.3 |
| `run/thread_panic` | pass | 5.1 |
| `run/threads` | pass | 5.4 |
| `run/trait_default_methods` | pass | 11.3 |
| `run/traits` | pass | 5.5 |
| `run/traits_generic_more` | pass | 6.5 |
| `run/traits_more` | pass | 5.3 |
| `run/types_order` | pass | 6.9 |
| `run/unbounded_channel_try_send` | pass | 5.5 |
| `run/while_let` | pass | 5.6 |
| `probe/array_copy_call` | pass | 4.9 |
| `probe/array_copy_const` | pass | 5.0 |
| `probe/array_copy_index` | pass | 5.0 |
| `probe/array_copy_push` | pass | 5.0 |
| `probe/array_methods_basic` | pass | 5.3 |
| `probe/array_methods_hof` | pass | 5.1 |
| `probe/array_sort_int` | pass | 5.4 |
| `probe/channel_basic` | pass | 5.6 |
| `probe/channel_bounded` | pass | 5.2 |
| `probe/channel_bounded_capacity_panic` | pass | 6.1 |
| `probe/channel_closed_panic` | pass | 5.0 |
| `probe/clock_epoch` | pass | 45.6 |
| `probe/closure_capture_value` | pass | 5.6 |
| `probe/const_lazy_init` | pass | 5.5 |
| `probe/enum_value_semantics` | pass | 5.3 |
| `probe/eprintln_basic` | pass | 5.2 |
| `probe/eval_order_calls` | pass | 6.5 |
| `probe/float_mod` | pass | 5.2 |
| `probe/float_nan_compare` | pass | 5.3 |
| `probe/float_ops` | pass | 5.5 |
| `probe/float_parse` | pass | 5.6 |
| `probe/float_parse_hex` | pass | 6.1 |
| `probe/float_print` | pass | 5.4 |
| `probe/format_nonliteral` | pass | 5.4 |
| `probe/if_let_panic` | pass | 5.3 |
| `probe/if_let_probe` | pass | 6.2 |
| `probe/int_bounds` | pass | 5.4 |
| `probe/int_float_convert_nan` | pass | 5.1 |
| `probe/int_float_convert_range` | pass | 5.0 |
| `probe/int_float_convert_valid` | pass | 5.6 |
| `probe/int_parse_invalid_msg` | pass | 5.3 |
| `probe/int_parse_overflow` | pass | 5.6 |
| `probe/int_parse_valid` | pass | 5.2 |
| `probe/int_parse_whitespace` | pass | 5.0 |
| `probe/json_shortest_float` | pass | 8.0 |
| `probe/loop_closed_form` | pass | 5.8 |
| `probe/map_value_semantics` | pass | 5.8 |
| `probe/match_exhaustive` | pass | 5.7 |
| `probe/math_functions` | pass | 5.1 |
| `probe/nested_value_semantics` | pass | 7.5 |
| `probe/option_result_flow` | pass | 5.8 |
| `probe/print_eval_order` | pass | 6.0 |
| `probe/runtime_io_edges` | pass | 8.4 |
| `probe/string_core` | pass | 5.0 |
| `probe/string_iteration` | pass | 4.4 |
| `probe/string_methods` | pass | 4.7 |
| `probe/struct_value_semantics` | pass | 4.9 |
| `probe/thread_panic_join` | pass | 5.0 |
| `probe/threads_shared` | pass | 5.2 |
| `probe/trait_default_dispatch` | pass | 5.0 |
| `probe/while_let_probe` | pass | 5.9 |
| `native/args` | pass | 5.5 |
| `native/arith` | pass | 5.1 |
| `native/arrays` | pass | 5.9 |
| `native/consts` | pass | 5.1 |
| `native/control` | pass | 5.1 |
| `native/exit_builtin` | pass | 4.9 |
| `native/exit_code` | pass | 5.1 |
| `native/floats` | pass | 5.2 |
| `native/funcs` | pass | 5.3 |
| `native/panic_assert` | pass | 5.1 |
| `native/panic_div` | pass | 4.9 |
| `native/panic_mod` | pass | 5.0 |
| `native/panic_oob` | pass | 5.4 |
| `native/panic_shift` | pass | 5.5 |
| `native/strings` | pass | 5.6 |
| `compile_fail/ambiguous_trait_method` | pass | 2.0 |
| `compile_fail/bool_nonexhaustive` | pass | 2.1 |
| `compile_fail/box_bad_method` | pass | 2.0 |
| `compile_fail/box_const_set` | pass | 1.8 |
| `compile_fail/box_get_mismatch` | pass | 2.7 |
| `compile_fail/box_infer_payload` | pass | 2.6 |
| `compile_fail/box_new_wrong_payload` | pass | 2.9 |
| `compile_fail/box_set_immutable` | pass | 2.3 |
| `compile_fail/box_set_mismatch` | pass | 2.4 |
| `compile_fail/break_outside_loop` | pass | 2.2 |
| `compile_fail/captured_mutation` | pass | 2.1 |
| `compile_fail/duplicate_function` | pass | 2.3 |
| `compile_fail/duplicate_method` | pass | 2.2 |
| `compile_fail/duplicate_type` | pass | 2.1 |
| `compile_fail/dyn_coerce_not_impl` | pass | 2.3 |
| `compile_fail/dyn_generic_method` | pass | 2.1 |
| `compile_fail/dyn_inherent_method` | pass | 2.5 |
| `compile_fail/dyn_non_trait` | pass | 2.4 |
| `compile_fail/dyn_order` | pass | 2.5 |
| `compile_fail/dyn_receiver_mutation` | pass | 2.8 |
| `compile_fail/dyn_self_param` | pass | 2.1 |
| `compile_fail/dyn_self_return` | pass | 2.1 |
| `compile_fail/dyn_static_call` | pass | 2.0 |
| `compile_fail/dyn_static_decl` | pass | 1.9 |
| `compile_fail/dyn_trait_as_type` | pass | 2.3 |
| `compile_fail/dyn_unknown_trait` | pass | 2.3 |
| `compile_fail/expr_depth_too_deep` | pass | 15.7 |
| `compile_fail/for_over_map` | pass | 2.5 |
| `compile_fail/format_too_few` | pass | 2.3 |
| `compile_fail/format_too_many` | pass | 2.4 |
| `compile_fail/format_unmatched_brace` | pass | 2.4 |
| `compile_fail/function_field_equality` | pass | 2.7 |
| `compile_fail/function_value_mismatch` | pass | 3.6 |
| `compile_fail/generic_impl_bound` | pass | 2.2 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 2.0 |
| `compile_fail/generic_method_unbound` | pass | 2.1 |
| `compile_fail/if_let_binding_scope` | pass | 2.3 |
| `compile_fail/if_let_else_binding_scope` | pass | 2.4 |
| `compile_fail/if_let_never_scrutinee` | pass | 2.1 |
| `compile_fail/if_let_no_else_value` | pass | 2.2 |
| `compile_fail/if_let_or_pattern_binding` | pass | 2.0 |
| `compile_fail/if_let_pattern_mismatch` | pass | 2.1 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 2.1 |
| `compile_fail/if_let_type_mismatch` | pass | 2.2 |
| `compile_fail/if_without_else_value` | pass | 2.3 |
| `compile_fail/immutable_assignment` | pass | 2.2 |
| `compile_fail/lambda_return_mismatch` | pass | 2.2 |
| `compile_fail/map_bad_key` | pass | 3.1 |
| `compile_fail/match_after_catchall` | pass | 2.4 |
| `compile_fail/match_guard_after_catchall` | pass | 2.2 |
| `compile_fail/match_guard_nonexhaustive` | pass | 2.2 |
| `compile_fail/match_guard_partial` | pass | 2.3 |
| `compile_fail/match_guard_type` | pass | 2.4 |
| `compile_fail/match_or_nested_binding` | pass | 2.4 |
| `compile_fail/match_or_pattern_bindings` | pass | 2.3 |
| `compile_fail/match_range_empty` | pass | 2.2 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 2.4 |
| `compile_fail/match_range_non_int` | pass | 2.3 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 2.3 |
| `compile_fail/match_range_non_literal` | pass | 2.1 |
| `compile_fail/match_range_nonexhaustive` | pass | 2.2 |
| `compile_fail/match_range_or_binding` | pass | 2.2 |
| `compile_fail/match_range_reversed` | pass | 2.2 |
| `compile_fail/match_struct_after_catchall` | pass | 2.3 |
| `compile_fail/match_struct_binding_immutable` | pass | 2.3 |
| `compile_fail/match_struct_binding_scope` | pass | 2.4 |
| `compile_fail/match_struct_duplicate_field` | pass | 2.3 |
| `compile_fail/match_struct_missing_field` | pass | 2.4 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 2.3 |
| `compile_fail/match_struct_non_struct` | pass | 2.2 |
| `compile_fail/match_struct_nonexhaustive` | pass | 2.3 |
| `compile_fail/match_struct_or_binding` | pass | 2.5 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 2.3 |
| `compile_fail/match_struct_unknown_field` | pass | 2.2 |
| `compile_fail/match_struct_wrong_type` | pass | 2.4 |
| `compile_fail/missing_return` | pass | 2.2 |
| `compile_fail/missing_trait_bound` | pass | 2.2 |
| `compile_fail/mutate_during_iteration` | pass | 2.1 |
| `compile_fail/nested_nonexhaustive` | pass | 2.0 |
| `compile_fail/none_unbound` | pass | 2.1 |
| `compile_fail/nonexhaustive_match` | pass | 2.0 |
| `compile_fail/print_function` | pass | 2.3 |
| `compile_fail/range_outside_for` | pass | 2.1 |
| `compile_fail/recursive_alias` | pass | 2.1 |
| `compile_fail/recursive_alias_struct` | pass | 2.3 |
| `compile_fail/recursive_enum_payload` | pass | 2.2 |
| `compile_fail/recursive_struct` | pass | 2.1 |
| `compile_fail/recursive_struct_array` | pass | 2.2 |
| `compile_fail/reserved_alias_name` | pass | 2.2 |
| `compile_fail/reserved_struct_name` | pass | 2.1 |
| `compile_fail/reserved_type_param` | pass | 2.4 |
| `compile_fail/return_in_const` | pass | 2.1 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 2.4 |
| `compile_fail/static_via_instance` | pass | 2.2 |
| `compile_fail/trait_bound_not_satisfied` | pass | 2.4 |
| `compile_fail/trait_default_field_access` | pass | 2.3 |
| `compile_fail/trait_default_missing_required` | pass | 2.0 |
| `compile_fail/trait_default_override_mismatch` | pass | 2.2 |
| `compile_fail/trait_impl_duplicate` | pass | 2.2 |
| `compile_fail/trait_missing_method` | pass | 2.2 |
| `compile_fail/trait_signature_mismatch` | pass | 2.1 |
| `compile_fail/try_error_mismatch` | pass | 2.1 |
| `compile_fail/type_mismatch` | pass | 1.9 |
| `compile_fail/unbound_generic` | pass | 2.2 |
| `compile_fail/unknown_field` | pass | 2.1 |
| `compile_fail/unknown_method` | pass | 2.1 |
| `compile_fail/while_let_binding_scope` | pass | 2.4 |
| `compile_fail/while_let_body_type` | pass | 2.3 |
| `compile_fail/while_let_pattern_mismatch` | pass | 2.5 |
| `compile_fail/wrong_arg_count` | pass | 2.2 |
| `probe_compile_fail/const_cycle` | pass | 8.4 |
| `probe_compile_fail/for_iter_modify_root` | pass | 2.4 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 2.4 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 2.4 |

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
