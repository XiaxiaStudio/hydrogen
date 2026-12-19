# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `8fa44d77104f0f5a…`)
- Started: 2026-12-19T22:52:49+08:00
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

**281/281 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 91 | 91 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 120 | 120 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **281** | **281** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 19.5 |
| `run/alias2` | pass | 16.0 |
| `run/alias3` | pass | 16.9 |
| `run/basic` | pass | 9.3 |
| `run/bool_array` | pass | 8.9 |
| `run/bool_array_edges` | pass | 24.4 |
| `run/bool_array_full` | pass | 17.3 |
| `run/bool_array_oob_read` | pass | 8.3 |
| `run/bool_array_oob_write` | pass | 8.2 |
| `run/bounded_channel_blocking` | pass | 9.9 |
| `run/bounded_channel_capacity_negative` | pass | 9.4 |
| `run/bounded_channel_capacity_zero` | pass | 8.0 |
| `run/bounded_channel_close_recv_panic` | pass | 29.2 |
| `run/bounded_channel_close_send_panic` | pass | 29.6 |
| `run/bounded_channel_closed_try_send_panic` | pass | 9.2 |
| `run/bounded_channel_multi` | pass | 11.4 |
| `run/bounded_channel_recv_closed_panic` | pass | 9.0 |
| `run/bounded_channel_try_send` | pass | 9.5 |
| `run/box_recursive_lists` | pass | 11.3 |
| `run/box_recursive_trees` | pass | 11.1 |
| `run/box_value_semantics` | pass | 11.1 |
| `run/closures_loops` | pass | 9.4 |
| `run/collections` | pass | 17.0 |
| `run/concrete_trait_impl` | pass | 17.0 |
| `run/cond_shortcircuit` | pass | 14.5 |
| `run/cond_shortcircuit_panic` | pass | 15.9 |
| `run/const_lambda` | pass | 16.1 |
| `run/control` | pass | 16.1 |
| `run/dyn_trait_advanced` | pass | 24.0 |
| `run/dyn_trait_basic` | pass | 23.8 |
| `run/dyn_trait_eq_panic` | pass | 16.0 |
| `run/dyn_trait_value_semantics` | pass | 24.0 |
| `run/errors` | pass | 18.4 |
| `run/exit` | pass | 16.8 |
| `run/ffi_demo` | pass | 44.9 |
| `run/filled` | pass | 20.4 |
| `run/flow` | pass | 19.9 |
| `run/functions` | pass | 17.8 |
| `run/generic_enum` | pass | 22.3 |
| `run/generic_enum_static` | pass | 16.4 |
| `run/generic_infer` | pass | 18.4 |
| `run/generic_method_generic_fn` | pass | 22.1 |
| `run/generic_methods` | pass | 16.1 |
| `run/generics` | pass | 15.9 |
| `run/generics_more` | pass | 16.6 |
| `run/higher_order_values` | pass | 16.0 |
| `run/if_let` | pass | 31.2 |
| `run/import_main` | pass | 20.1 |
| `run/infer_literals` | pass | 16.1 |
| `run/int_limits` | pass | 15.9 |
| `run/io` | pass | 17.7 |
| `run/iterators_consumers` | pass | 21.6 |
| `run/iterators_core` | pass | 20.8 |
| `run/iterators_for_control` | pass | 19.8 |
| `run/iterators_semantics` | pass | 24.0 |
| `run/json_builtins` | pass | 19.5 |
| `run/large_frame_repro` | pass | 18.2 |
| `run/large_literal_sub` | pass | 17.9 |
| `run/long_slot_ops` | pass | 20.0 |
| `run/main_int` | pass | 16.0 |
| `run/many_params` | pass | 15.9 |
| `run/many_params_methods` | pass | 19.8 |
| `run/many_params_mixed` | pass | 17.8 |
| `run/map_fn` | pass | 14.3 |
| `run/map_panic_lambda` | pass | 16.2 |
| `run/map_struct` | pass | 18.3 |
| `run/match_guard_panic` | pass | 15.6 |
| `run/match_guards` | pass | 18.6 |
| `run/match_neg` | pass | 17.1 |
| `run/match_or_patterns` | pass | 19.2 |
| `run/match_range_patterns` | pass | 20.2 |
| `run/match_struct_patterns` | pass | 23.2 |
| `run/misc` | pass | 16.7 |
| `run/more` | pass | 20.0 |
| `run/oom_filled` | pass | 16.2 |
| `run/panic` | pass | 19.6 |
| `run/print_generic` | pass | 20.0 |
| `run/readme_sample` | pass | 16.7 |
| `run/readme_sample2` | pass | 19.0 |
| `run/reduce_fn` | pass | 16.2 |
| `run/slices` | pass | 15.8 |
| `run/sys_builtins` | pass | 54.6 |
| `run/thread_panic` | pass | 21.3 |
| `run/threads` | pass | 20.9 |
| `run/trait_default_methods` | pass | 14.3 |
| `run/traits` | pass | 9.8 |
| `run/traits_generic_more` | pass | 9.3 |
| `run/traits_more` | pass | 9.3 |
| `run/types_order` | pass | 9.4 |
| `run/unbounded_channel_try_send` | pass | 8.9 |
| `run/while_let` | pass | 10.7 |
| `probe/array_copy_call` | pass | 9.9 |
| `probe/array_copy_const` | pass | 8.6 |
| `probe/array_copy_index` | pass | 9.4 |
| `probe/array_copy_push` | pass | 9.4 |
| `probe/array_methods_basic` | pass | 9.1 |
| `probe/array_methods_hof` | pass | 10.1 |
| `probe/array_sort_int` | pass | 10.1 |
| `probe/channel_basic` | pass | 9.9 |
| `probe/channel_bounded` | pass | 10.1 |
| `probe/channel_bounded_capacity_panic` | pass | 9.6 |
| `probe/channel_closed_panic` | pass | 8.3 |
| `probe/clock_epoch` | pass | 49.7 |
| `probe/closure_capture_value` | pass | 9.3 |
| `probe/const_lazy_init` | pass | 9.2 |
| `probe/enum_value_semantics` | pass | 9.2 |
| `probe/eprintln_basic` | pass | 9.9 |
| `probe/eval_order_calls` | pass | 9.1 |
| `probe/float_mod` | pass | 9.1 |
| `probe/float_nan_compare` | pass | 8.7 |
| `probe/float_ops` | pass | 8.7 |
| `probe/float_parse` | pass | 9.1 |
| `probe/float_parse_hex` | pass | 9.6 |
| `probe/float_print` | pass | 9.0 |
| `probe/format_nonliteral` | pass | 8.5 |
| `probe/if_let_panic` | pass | 9.1 |
| `probe/if_let_probe` | pass | 10.0 |
| `probe/int_bounds` | pass | 9.7 |
| `probe/int_float_convert_nan` | pass | 9.2 |
| `probe/int_float_convert_range` | pass | 8.2 |
| `probe/int_float_convert_valid` | pass | 9.4 |
| `probe/int_parse_invalid_msg` | pass | 9.3 |
| `probe/int_parse_overflow` | pass | 7.9 |
| `probe/int_parse_valid` | pass | 9.1 |
| `probe/int_parse_whitespace` | pass | 8.4 |
| `probe/json_shortest_float` | pass | 11.3 |
| `probe/loop_closed_form` | pass | 9.7 |
| `probe/map_value_semantics` | pass | 9.1 |
| `probe/match_exhaustive` | pass | 8.8 |
| `probe/math_functions` | pass | 8.8 |
| `probe/nested_value_semantics` | pass | 10.7 |
| `probe/option_result_flow` | pass | 9.7 |
| `probe/print_eval_order` | pass | 9.4 |
| `probe/runtime_io_edges` | pass | 15.6 |
| `probe/string_core` | pass | 9.8 |
| `probe/string_iteration` | pass | 8.9 |
| `probe/string_methods` | pass | 9.3 |
| `probe/struct_value_semantics` | pass | 9.3 |
| `probe/thread_panic_join` | pass | 9.4 |
| `probe/threads_shared` | pass | 10.9 |
| `probe/trait_default_dispatch` | pass | 10.3 |
| `probe/while_let_probe` | pass | 9.8 |
| `native/args` | pass | 8.4 |
| `native/arith` | pass | 9.2 |
| `native/arrays` | pass | 9.3 |
| `native/consts` | pass | 8.6 |
| `native/control` | pass | 9.1 |
| `native/exit_builtin` | pass | 7.4 |
| `native/exit_code` | pass | 8.6 |
| `native/floats` | pass | 8.8 |
| `native/funcs` | pass | 8.8 |
| `native/panic_assert` | pass | 9.1 |
| `native/panic_div` | pass | 8.7 |
| `native/panic_mod` | pass | 7.7 |
| `native/panic_oob` | pass | 7.8 |
| `native/panic_shift` | pass | 8.6 |
| `native/strings` | pass | 6.2 |
| `compile_fail/ambiguous_trait_method` | pass | 3.8 |
| `compile_fail/bool_nonexhaustive` | pass | 4.2 |
| `compile_fail/box_bad_method` | pass | 4.0 |
| `compile_fail/box_const_set` | pass | 4.7 |
| `compile_fail/box_get_mismatch` | pass | 4.3 |
| `compile_fail/box_infer_payload` | pass | 4.5 |
| `compile_fail/box_new_wrong_payload` | pass | 4.4 |
| `compile_fail/box_set_immutable` | pass | 5.4 |
| `compile_fail/box_set_mismatch` | pass | 4.6 |
| `compile_fail/break_outside_loop` | pass | 4.1 |
| `compile_fail/captured_mutation` | pass | 4.6 |
| `compile_fail/duplicate_function` | pass | 4.3 |
| `compile_fail/duplicate_method` | pass | 4.2 |
| `compile_fail/duplicate_type` | pass | 3.9 |
| `compile_fail/dyn_coerce_not_impl` | pass | 4.6 |
| `compile_fail/dyn_generic_method` | pass | 4.1 |
| `compile_fail/dyn_inherent_method` | pass | 4.3 |
| `compile_fail/dyn_non_trait` | pass | 4.4 |
| `compile_fail/dyn_order` | pass | 4.5 |
| `compile_fail/dyn_receiver_mutation` | pass | 4.5 |
| `compile_fail/dyn_self_param` | pass | 4.3 |
| `compile_fail/dyn_self_return` | pass | 4.4 |
| `compile_fail/dyn_static_call` | pass | 4.4 |
| `compile_fail/dyn_static_decl` | pass | 4.4 |
| `compile_fail/dyn_trait_as_type` | pass | 4.7 |
| `compile_fail/dyn_unknown_trait` | pass | 4.3 |
| `compile_fail/expr_depth_too_deep` | pass | 17.4 |
| `compile_fail/for_over_map` | pass | 4.0 |
| `compile_fail/format_too_few` | pass | 4.7 |
| `compile_fail/format_too_many` | pass | 4.5 |
| `compile_fail/format_unmatched_brace` | pass | 4.2 |
| `compile_fail/function_field_equality` | pass | 4.0 |
| `compile_fail/function_value_mismatch` | pass | 4.7 |
| `compile_fail/generic_impl_bound` | pass | 4.4 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 4.0 |
| `compile_fail/generic_method_unbound` | pass | 4.7 |
| `compile_fail/if_let_binding_scope` | pass | 4.4 |
| `compile_fail/if_let_else_binding_scope` | pass | 4.1 |
| `compile_fail/if_let_never_scrutinee` | pass | 3.9 |
| `compile_fail/if_let_no_else_value` | pass | 4.6 |
| `compile_fail/if_let_or_pattern_binding` | pass | 3.9 |
| `compile_fail/if_let_pattern_mismatch` | pass | 3.9 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 4.1 |
| `compile_fail/if_let_type_mismatch` | pass | 4.4 |
| `compile_fail/if_without_else_value` | pass | 4.4 |
| `compile_fail/immutable_assignment` | pass | 6.4 |
| `compile_fail/iterator_chain_mismatch` | pass | 6.3 |
| `compile_fail/iterator_collect_wrong_type` | pass | 5.3 |
| `compile_fail/iterator_filter_non_bool` | pass | 4.3 |
| `compile_fail/iterator_for_non_iterable` | pass | 4.8 |
| `compile_fail/iterator_map_wrong_type` | pass | 4.4 |
| `compile_fail/iterator_next_immutable` | pass | 4.1 |
| `compile_fail/iterator_next_temporary` | pass | 4.4 |
| `compile_fail/iterator_type_arity` | pass | 4.4 |
| `compile_fail/iterator_unknown_method` | pass | 4.3 |
| `compile_fail/iterator_zip_non_iterator` | pass | 4.1 |
| `compile_fail/lambda_return_mismatch` | pass | 4.6 |
| `compile_fail/map_bad_key` | pass | 4.4 |
| `compile_fail/match_after_catchall` | pass | 4.2 |
| `compile_fail/match_guard_after_catchall` | pass | 4.4 |
| `compile_fail/match_guard_nonexhaustive` | pass | 4.7 |
| `compile_fail/match_guard_partial` | pass | 4.4 |
| `compile_fail/match_guard_type` | pass | 4.4 |
| `compile_fail/match_or_nested_binding` | pass | 4.8 |
| `compile_fail/match_or_pattern_bindings` | pass | 4.4 |
| `compile_fail/match_range_empty` | pass | 4.3 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 4.6 |
| `compile_fail/match_range_non_int` | pass | 4.6 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 4.3 |
| `compile_fail/match_range_non_literal` | pass | 4.0 |
| `compile_fail/match_range_nonexhaustive` | pass | 4.1 |
| `compile_fail/match_range_or_binding` | pass | 3.8 |
| `compile_fail/match_range_reversed` | pass | 4.0 |
| `compile_fail/match_struct_after_catchall` | pass | 4.4 |
| `compile_fail/match_struct_binding_immutable` | pass | 4.0 |
| `compile_fail/match_struct_binding_scope` | pass | 4.3 |
| `compile_fail/match_struct_duplicate_field` | pass | 4.0 |
| `compile_fail/match_struct_missing_field` | pass | 4.3 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 5.0 |
| `compile_fail/match_struct_non_struct` | pass | 4.4 |
| `compile_fail/match_struct_nonexhaustive` | pass | 4.2 |
| `compile_fail/match_struct_or_binding` | pass | 4.5 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 4.3 |
| `compile_fail/match_struct_unknown_field` | pass | 4.2 |
| `compile_fail/match_struct_wrong_type` | pass | 4.2 |
| `compile_fail/missing_return` | pass | 4.2 |
| `compile_fail/missing_trait_bound` | pass | 4.2 |
| `compile_fail/mutate_during_iteration` | pass | 4.0 |
| `compile_fail/nested_nonexhaustive` | pass | 4.4 |
| `compile_fail/none_unbound` | pass | 4.1 |
| `compile_fail/nonexhaustive_match` | pass | 4.0 |
| `compile_fail/print_function` | pass | 4.3 |
| `compile_fail/range_outside_for` | pass | 4.7 |
| `compile_fail/recursive_alias` | pass | 4.5 |
| `compile_fail/recursive_alias_struct` | pass | 5.1 |
| `compile_fail/recursive_enum_payload` | pass | 6.0 |
| `compile_fail/recursive_struct` | pass | 4.9 |
| `compile_fail/recursive_struct_array` | pass | 4.1 |
| `compile_fail/reserved_alias_name` | pass | 4.1 |
| `compile_fail/reserved_struct_name` | pass | 3.7 |
| `compile_fail/reserved_type_param` | pass | 3.7 |
| `compile_fail/return_in_const` | pass | 4.6 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 4.1 |
| `compile_fail/static_via_instance` | pass | 4.5 |
| `compile_fail/trait_bound_not_satisfied` | pass | 4.4 |
| `compile_fail/trait_default_field_access` | pass | 4.4 |
| `compile_fail/trait_default_missing_required` | pass | 4.1 |
| `compile_fail/trait_default_override_mismatch` | pass | 4.2 |
| `compile_fail/trait_impl_duplicate` | pass | 3.8 |
| `compile_fail/trait_missing_method` | pass | 3.9 |
| `compile_fail/trait_signature_mismatch` | pass | 4.2 |
| `compile_fail/try_error_mismatch` | pass | 4.2 |
| `compile_fail/type_mismatch` | pass | 3.8 |
| `compile_fail/unbound_generic` | pass | 4.0 |
| `compile_fail/unknown_field` | pass | 4.8 |
| `compile_fail/unknown_method` | pass | 4.1 |
| `compile_fail/while_let_binding_scope` | pass | 4.2 |
| `compile_fail/while_let_body_type` | pass | 5.8 |
| `compile_fail/while_let_pattern_mismatch` | pass | 4.3 |
| `compile_fail/wrong_arg_count` | pass | 3.9 |
| `probe_compile_fail/const_cycle` | pass | 4.1 |
| `probe_compile_fail/for_iter_modify_root` | pass | 4.5 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 4.0 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 4.4 |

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
