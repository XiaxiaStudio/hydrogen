# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `acb12c1830ba78aa…`)
- Started: 2026-12-20T11:30:31+08:00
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

**389/389 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 132 | 132 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 187 | 187 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **389** | **389** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 18.1 |
| `run/alias2` | pass | 18.1 |
| `run/alias3` | pass | 23.9 |
| `run/array_patterns_exhaustive` | pass | 17.7 |
| `run/array_patterns_generics` | pass | 18.4 |
| `run/array_patterns_match` | pass | 23.7 |
| `run/array_patterns_sugar` | pass | 21.5 |
| `run/assoc_types_basic` | pass | 18.4 |
| `run/assoc_types_generic` | pass | 24.1 |
| `run/basic` | pass | 20.1 |
| `run/bool_array` | pass | 18.6 |
| `run/bool_array_edges` | pass | 32.7 |
| `run/bool_array_full` | pass | 34.7 |
| `run/bool_array_oob_read` | pass | 18.9 |
| `run/bool_array_oob_write` | pass | 18.6 |
| `run/bounded_channel_blocking` | pass | 16.0 |
| `run/bounded_channel_capacity_negative` | pass | 15.7 |
| `run/bounded_channel_capacity_zero` | pass | 16.6 |
| `run/bounded_channel_close_recv_panic` | pass | 48.8 |
| `run/bounded_channel_close_send_panic` | pass | 35.2 |
| `run/bounded_channel_closed_try_send_panic` | pass | 18.7 |
| `run/bounded_channel_multi` | pass | 27.9 |
| `run/bounded_channel_recv_closed_panic` | pass | 16.7 |
| `run/bounded_channel_try_send` | pass | 17.8 |
| `run/box_recursive_lists` | pass | 27.8 |
| `run/box_recursive_trees` | pass | 24.1 |
| `run/box_value_semantics` | pass | 22.4 |
| `run/closures_loops` | pass | 19.5 |
| `run/collections` | pass | 14.7 |
| `run/concrete_trait_impl` | pass | 15.0 |
| `run/cond_shortcircuit` | pass | 18.7 |
| `run/cond_shortcircuit_panic` | pass | 18.1 |
| `run/const_lambda` | pass | 20.9 |
| `run/control` | pass | 20.7 |
| `run/dyn_trait_advanced` | pass | 31.9 |
| `run/dyn_trait_basic` | pass | 20.0 |
| `run/dyn_trait_eq_panic` | pass | 16.0 |
| `run/dyn_trait_value_semantics` | pass | 31.4 |
| `run/errors` | pass | 13.3 |
| `run/exit` | pass | 9.0 |
| `run/ffi_demo` | pass | 54.5 |
| `run/filled` | pass | 15.5 |
| `run/flow` | pass | 19.8 |
| `run/functions` | pass | 15.0 |
| `run/game_audio` | pass | 118.2 |
| `run/game_canvas` | pass | 103.3 |
| `run/game_codecs` | pass | 98.2 |
| `run/game_headless` | pass | 51.6 |
| `run/game_input` | pass | 88.4 |
| `run/generic_enum` | pass | 16.7 |
| `run/generic_enum_static` | pass | 20.0 |
| `run/generic_infer` | pass | 18.7 |
| `run/generic_method_generic_fn` | pass | 15.9 |
| `run/generic_methods` | pass | 17.3 |
| `run/generic_trait_methods` | pass | 19.0 |
| `run/generics` | pass | 20.0 |
| `run/generics_more` | pass | 15.8 |
| `run/higher_order_values` | pass | 16.0 |
| `run/if_let` | pass | 24.5 |
| `run/import_main` | pass | 16.3 |
| `run/infer_literals` | pass | 20.3 |
| `run/int_limits` | pass | 14.3 |
| `run/io` | pass | 17.0 |
| `run/iterators_consumers` | pass | 22.0 |
| `run/iterators_core` | pass | 19.1 |
| `run/iterators_for_control` | pass | 23.8 |
| `run/iterators_semantics` | pass | 27.8 |
| `run/json_builtins` | pass | 23.9 |
| `run/large_frame_repro` | pass | 18.7 |
| `run/large_literal_sub` | pass | 21.1 |
| `run/long_slot_ops` | pass | 19.0 |
| `run/main_int` | pass | 15.5 |
| `run/many_params` | pass | 21.6 |
| `run/many_params_methods` | pass | 18.5 |
| `run/many_params_mixed` | pass | 21.3 |
| `run/map_fn` | pass | 18.9 |
| `run/map_panic_lambda` | pass | 16.7 |
| `run/map_struct` | pass | 14.4 |
| `run/match_guard_panic` | pass | 21.3 |
| `run/match_guards` | pass | 20.4 |
| `run/match_neg` | pass | 24.0 |
| `run/match_or_patterns` | pass | 20.0 |
| `run/match_range_patterns` | pass | 24.1 |
| `run/match_struct_patterns` | pass | 31.8 |
| `run/misc` | pass | 14.2 |
| `run/more` | pass | 10.5 |
| `run/oom_filled` | pass | 15.6 |
| `run/panic` | pass | 19.9 |
| `run/print_generic` | pass | 12.6 |
| `run/readme_sample` | pass | 15.3 |
| `run/readme_sample2` | pass | 15.4 |
| `run/reduce_fn` | pass | 16.1 |
| `run/set_basics` | pass | 20.1 |
| `run/set_elements` | pass | 23.7 |
| `run/set_generics_iter` | pass | 20.3 |
| `run/slices` | pass | 15.4 |
| `run/stdlib_datetime` | pass | 35.5 |
| `run/stdlib_httpc` | pass | 24.6 |
| `run/stdlib_log` | pass | 16.4 |
| `run/stdlib_regex` | pass | 53.8 |
| `run/sync_condvar` | pass | 57.7 |
| `run/sync_guards_and_generics` | pass | 31.9 |
| `run/sync_mutex_counter` | pass | 30.3 |
| `run/sync_mutex_deadlock_panic` | pass | 18.1 |
| `run/sync_once` | pass | 43.5 |
| `run/sync_rwlock` | pass | 22.6 |
| `run/sys_builtins` | pass | 71.9 |
| `run/systems_allocator_pool` | pass | 33.6 |
| `run/systems_atomic_cas` | pass | 33.4 |
| `run/systems_atomic_counter` | pass | 22.4 |
| `run/systems_atomic_fence_order` | pass | 53.6 |
| `run/systems_atomic_handles` | pass | 22.5 |
| `run/systems_atomic_widths` | pass | 23.8 |
| `run/systems_layout_queries` | pass | 20.0 |
| `run/systems_panic_assert` | pass | 20.2 |
| `run/systems_panic_handler` | pass | 19.9 |
| `run/systems_panic_oom` | pass | 19.8 |
| `run/systems_ptr_generics` | pass | 19.9 |
| `run/systems_raw_alloc` | pass | 19.9 |
| `run/systems_raw_ptr_basic` | pass | 16.0 |
| `run/systems_raw_ptr_layout` | pass | 16.1 |
| `run/systems_volatile` | pass | 20.1 |
| `run/tcp_repeated_connect` | pass | 17.5 |
| `run/thread_panic` | pass | 23.4 |
| `run/threads` | pass | 31.8 |
| `run/trait_default_methods` | pass | 14.0 |
| `run/traits` | pass | 16.9 |
| `run/traits_generic_more` | pass | 25.6 |
| `run/traits_more` | pass | 18.1 |
| `run/types_order` | pass | 29.1 |
| `run/unbounded_channel_try_send` | pass | 23.0 |
| `run/while_let` | pass | 23.4 |
| `probe/array_copy_call` | pass | 16.6 |
| `probe/array_copy_const` | pass | 20.8 |
| `probe/array_copy_index` | pass | 16.9 |
| `probe/array_copy_push` | pass | 16.2 |
| `probe/array_methods_basic` | pass | 16.5 |
| `probe/array_methods_hof` | pass | 17.1 |
| `probe/array_sort_int` | pass | 15.8 |
| `probe/channel_basic` | pass | 15.9 |
| `probe/channel_bounded` | pass | 19.9 |
| `probe/channel_bounded_capacity_panic` | pass | 16.5 |
| `probe/channel_closed_panic` | pass | 18.1 |
| `probe/clock_epoch` | pass | 57.7 |
| `probe/closure_capture_value` | pass | 19.9 |
| `probe/const_lazy_init` | pass | 16.9 |
| `probe/enum_value_semantics` | pass | 17.0 |
| `probe/eprintln_basic` | pass | 16.4 |
| `probe/eval_order_calls` | pass | 17.5 |
| `probe/float_mod` | pass | 18.9 |
| `probe/float_nan_compare` | pass | 23.2 |
| `probe/float_ops` | pass | 15.9 |
| `probe/float_parse` | pass | 21.4 |
| `probe/float_parse_hex` | pass | 18.9 |
| `probe/float_print` | pass | 16.2 |
| `probe/format_nonliteral` | pass | 16.7 |
| `probe/if_let_panic` | pass | 26.2 |
| `probe/if_let_probe` | pass | 16.5 |
| `probe/int_bounds` | pass | 15.6 |
| `probe/int_float_convert_nan` | pass | 17.7 |
| `probe/int_float_convert_range` | pass | 18.4 |
| `probe/int_float_convert_valid` | pass | 16.1 |
| `probe/int_parse_invalid_msg` | pass | 16.7 |
| `probe/int_parse_overflow` | pass | 21.2 |
| `probe/int_parse_valid` | pass | 14.2 |
| `probe/int_parse_whitespace` | pass | 15.6 |
| `probe/json_shortest_float` | pass | 22.8 |
| `probe/loop_closed_form` | pass | 17.6 |
| `probe/map_value_semantics` | pass | 19.0 |
| `probe/match_exhaustive` | pass | 17.6 |
| `probe/math_functions` | pass | 16.9 |
| `probe/nested_value_semantics` | pass | 25.1 |
| `probe/option_result_flow` | pass | 22.7 |
| `probe/print_eval_order` | pass | 18.1 |
| `probe/runtime_io_edges` | pass | 77.5 |
| `probe/string_core` | pass | 20.3 |
| `probe/string_iteration` | pass | 15.9 |
| `probe/string_methods` | pass | 15.8 |
| `probe/struct_value_semantics` | pass | 19.7 |
| `probe/thread_panic_join` | pass | 16.4 |
| `probe/threads_shared` | pass | 20.8 |
| `probe/trait_default_dispatch` | pass | 18.7 |
| `probe/while_let_probe` | pass | 20.3 |
| `native/args` | pass | 15.7 |
| `native/arith` | pass | 16.2 |
| `native/arrays` | pass | 16.4 |
| `native/consts` | pass | 16.1 |
| `native/control` | pass | 15.4 |
| `native/exit_builtin` | pass | 20.0 |
| `native/exit_code` | pass | 19.9 |
| `native/floats` | pass | 14.9 |
| `native/funcs` | pass | 21.0 |
| `native/panic_assert` | pass | 16.3 |
| `native/panic_div` | pass | 15.8 |
| `native/panic_mod` | pass | 12.6 |
| `native/panic_oob` | pass | 13.5 |
| `native/panic_shift` | pass | 9.3 |
| `native/strings` | pass | 10.0 |
| `compile_fail/allocator_bad_signature` | pass | 4.7 |
| `compile_fail/allocator_missing_method` | pass | 4.7 |
| `compile_fail/ambiguous_trait_method` | pass | 4.6 |
| `compile_fail/array_pattern_duplicate_binding` | pass | 8.1 |
| `compile_fail/array_pattern_element_type` | pass | 12.0 |
| `compile_fail/array_pattern_multiple_rest` | pass | 9.2 |
| `compile_fail/array_pattern_non_array` | pass | 6.8 |
| `compile_fail/array_pattern_non_exhaustive` | pass | 9.5 |
| `compile_fail/array_pattern_open_non_exhaustive` | pass | 6.4 |
| `compile_fail/array_pattern_unreachable` | pass | 8.0 |
| `compile_fail/assoc_bound_not_satisfied` | pass | 7.9 |
| `compile_fail/assoc_duplicate_impl_type` | pass | 8.1 |
| `compile_fail/assoc_missing_impl_type` | pass | 8.0 |
| `compile_fail/assoc_projection_no_impl` | pass | 6.3 |
| `compile_fail/assoc_projection_recursive` | pass | 10.7 |
| `compile_fail/assoc_projection_unconstrained` | pass | 14.0 |
| `compile_fail/assoc_signature_mismatch` | pass | 6.8 |
| `compile_fail/assoc_unknown_impl_type` | pass | 6.8 |
| `compile_fail/atomic_bool_fetch_add` | pass | 6.5 |
| `compile_fail/atomic_cas_failure_release` | pass | 7.5 |
| `compile_fail/atomic_cas_failure_stronger` | pass | 7.5 |
| `compile_fail/atomic_const_init` | pass | 9.0 |
| `compile_fail/atomic_format_forbidden` | pass | 15.4 |
| `compile_fail/atomic_invalid_ordering_value` | pass | 7.8 |
| `compile_fail/atomic_load_release` | pass | 7.9 |
| `compile_fail/atomic_new_wrong_value` | pass | 7.1 |
| `compile_fail/atomic_ordering_type_mismatch` | pass | 8.1 |
| `compile_fail/atomic_store_acquire` | pass | 11.2 |
| `compile_fail/atomic_unknown_method` | pass | 12.3 |
| `compile_fail/bool_nonexhaustive` | pass | 6.8 |
| `compile_fail/box_bad_method` | pass | 14.8 |
| `compile_fail/box_const_set` | pass | 6.7 |
| `compile_fail/box_get_mismatch` | pass | 7.8 |
| `compile_fail/box_infer_payload` | pass | 9.6 |
| `compile_fail/box_new_wrong_payload` | pass | 6.3 |
| `compile_fail/box_set_immutable` | pass | 8.4 |
| `compile_fail/box_set_mismatch` | pass | 7.7 |
| `compile_fail/break_outside_loop` | pass | 9.4 |
| `compile_fail/captured_mutation` | pass | 6.5 |
| `compile_fail/cast_invalid` | pass | 8.4 |
| `compile_fail/duplicate_function` | pass | 10.7 |
| `compile_fail/duplicate_method` | pass | 6.2 |
| `compile_fail/duplicate_type` | pass | 6.4 |
| `compile_fail/dyn_assoc_type_not_object_safe` | pass | 7.9 |
| `compile_fail/dyn_coerce_not_impl` | pass | 7.9 |
| `compile_fail/dyn_generic_method` | pass | 9.7 |
| `compile_fail/dyn_inherent_method` | pass | 8.0 |
| `compile_fail/dyn_non_trait` | pass | 6.1 |
| `compile_fail/dyn_order` | pass | 8.2 |
| `compile_fail/dyn_receiver_mutation` | pass | 8.5 |
| `compile_fail/dyn_self_param` | pass | 7.9 |
| `compile_fail/dyn_self_return` | pass | 9.2 |
| `compile_fail/dyn_static_call` | pass | 6.3 |
| `compile_fail/dyn_static_decl` | pass | 7.8 |
| `compile_fail/dyn_trait_as_type` | pass | 7.0 |
| `compile_fail/dyn_unknown_trait` | pass | 7.7 |
| `compile_fail/expr_depth_too_deep` | pass | 38.4 |
| `compile_fail/for_over_map` | pass | 12.3 |
| `compile_fail/format_too_few` | pass | 10.9 |
| `compile_fail/format_too_many` | pass | 10.3 |
| `compile_fail/format_unmatched_brace` | pass | 8.3 |
| `compile_fail/function_field_equality` | pass | 7.7 |
| `compile_fail/function_value_mismatch` | pass | 8.1 |
| `compile_fail/generic_impl_bound` | pass | 12.5 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 10.3 |
| `compile_fail/generic_method_unbound` | pass | 12.2 |
| `compile_fail/generic_trait_method_arg_mismatch` | pass | 9.3 |
| `compile_fail/generic_trait_method_bound_not_satisfied` | pass | 7.3 |
| `compile_fail/generic_trait_method_impl_mismatch` | pass | 10.9 |
| `compile_fail/global_allocator_bad_signature` | pass | 7.0 |
| `compile_fail/global_allocator_duplicate` | pass | 8.8 |
| `compile_fail/global_allocator_missing_impl` | pass | 7.8 |
| `compile_fail/if_let_binding_scope` | pass | 7.7 |
| `compile_fail/if_let_else_binding_scope` | pass | 10.8 |
| `compile_fail/if_let_never_scrutinee` | pass | 10.9 |
| `compile_fail/if_let_no_else_value` | pass | 8.6 |
| `compile_fail/if_let_or_pattern_binding` | pass | 7.0 |
| `compile_fail/if_let_pattern_mismatch` | pass | 13.9 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 13.0 |
| `compile_fail/if_let_type_mismatch` | pass | 7.7 |
| `compile_fail/if_without_else_value` | pass | 7.9 |
| `compile_fail/immutable_assignment` | pass | 9.7 |
| `compile_fail/iterator_chain_mismatch` | pass | 7.3 |
| `compile_fail/iterator_collect_wrong_type` | pass | 13.1 |
| `compile_fail/iterator_filter_non_bool` | pass | 7.5 |
| `compile_fail/iterator_for_non_iterable` | pass | 7.8 |
| `compile_fail/iterator_map_wrong_type` | pass | 7.7 |
| `compile_fail/iterator_next_immutable` | pass | 7.8 |
| `compile_fail/iterator_next_temporary` | pass | 7.8 |
| `compile_fail/iterator_type_arity` | pass | 9.6 |
| `compile_fail/iterator_unknown_method` | pass | 9.4 |
| `compile_fail/iterator_zip_non_iterator` | pass | 7.9 |
| `compile_fail/lambda_return_mismatch` | pass | 7.0 |
| `compile_fail/layout_generic_size_of` | pass | 6.4 |
| `compile_fail/layout_offset_non_struct` | pass | 9.0 |
| `compile_fail/map_bad_key` | pass | 9.6 |
| `compile_fail/match_after_catchall` | pass | 8.0 |
| `compile_fail/match_guard_after_catchall` | pass | 12.0 |
| `compile_fail/match_guard_nonexhaustive` | pass | 9.2 |
| `compile_fail/match_guard_partial` | pass | 7.6 |
| `compile_fail/match_guard_type` | pass | 7.6 |
| `compile_fail/match_or_nested_binding` | pass | 5.6 |
| `compile_fail/match_or_pattern_bindings` | pass | 8.4 |
| `compile_fail/match_range_empty` | pass | 6.6 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 6.4 |
| `compile_fail/match_range_non_int` | pass | 9.7 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 10.0 |
| `compile_fail/match_range_non_literal` | pass | 8.6 |
| `compile_fail/match_range_nonexhaustive` | pass | 9.1 |
| `compile_fail/match_range_or_binding` | pass | 8.0 |
| `compile_fail/match_range_reversed` | pass | 10.2 |
| `compile_fail/match_struct_after_catchall` | pass | 8.3 |
| `compile_fail/match_struct_binding_immutable` | pass | 9.7 |
| `compile_fail/match_struct_binding_scope` | pass | 6.3 |
| `compile_fail/match_struct_duplicate_field` | pass | 9.5 |
| `compile_fail/match_struct_missing_field` | pass | 7.4 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 8.6 |
| `compile_fail/match_struct_non_struct` | pass | 7.3 |
| `compile_fail/match_struct_nonexhaustive` | pass | 7.3 |
| `compile_fail/match_struct_or_binding` | pass | 7.9 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 11.8 |
| `compile_fail/match_struct_unknown_field` | pass | 7.9 |
| `compile_fail/match_struct_wrong_type` | pass | 4.0 |
| `compile_fail/missing_return` | pass | 7.8 |
| `compile_fail/missing_trait_bound` | pass | 5.5 |
| `compile_fail/mutate_during_iteration` | pass | 7.1 |
| `compile_fail/nested_nonexhaustive` | pass | 7.4 |
| `compile_fail/none_unbound` | pass | 8.3 |
| `compile_fail/nonexhaustive_match` | pass | 11.8 |
| `compile_fail/panic_handler_bad_param` | pass | 9.2 |
| `compile_fail/panic_handler_duplicate` | pass | 9.6 |
| `compile_fail/panic_handler_not_fn` | pass | 6.1 |
| `compile_fail/panic_handler_wrong_return` | pass | 7.1 |
| `compile_fail/print_function` | pass | 9.1 |
| `compile_fail/ptr_method_on_non_pointer` | pass | 7.0 |
| `compile_fail/range_outside_for` | pass | 8.8 |
| `compile_fail/raw_alloc_outside_unsafe` | pass | 7.8 |
| `compile_fail/recursive_alias` | pass | 7.0 |
| `compile_fail/recursive_alias_struct` | pass | 7.7 |
| `compile_fail/recursive_enum_payload` | pass | 8.1 |
| `compile_fail/recursive_struct` | pass | 7.8 |
| `compile_fail/recursive_struct_array` | pass | 4.1 |
| `compile_fail/repr_conflict` | pass | 7.9 |
| `compile_fail/reserved_alias_name` | pass | 8.0 |
| `compile_fail/reserved_struct_name` | pass | 7.8 |
| `compile_fail/reserved_type_param` | pass | 8.1 |
| `compile_fail/return_in_const` | pass | 4.0 |
| `compile_fail/set_bad_element_atomic` | pass | 8.0 |
| `compile_fail/set_bad_element_function` | pass | 7.8 |
| `compile_fail/set_bad_element_iterator` | pass | 7.9 |
| `compile_fail/set_bad_element_struct` | pass | 3.9 |
| `compile_fail/set_eq_non_set` | pass | 8.4 |
| `compile_fail/set_immutable_insert` | pass | 7.9 |
| `compile_fail/set_insert_arg_type` | pass | 7.3 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 4.6 |
| `compile_fail/static_via_instance` | pass | 11.5 |
| `compile_fail/sync_condvar_wait_type` | pass | 8.0 |
| `compile_fail/sync_format_unsupported` | pass | 9.1 |
| `compile_fail/sync_generic_misuse` | pass | 7.3 |
| `compile_fail/sync_guard_eq` | pass | 11.8 |
| `compile_fail/sync_immutable_guard_set` | pass | 8.9 |
| `compile_fail/sync_once_closure_return` | pass | 7.6 |
| `compile_fail/sync_payload_type_mismatch` | pass | 7.4 |
| `compile_fail/sync_rwreadguard_set` | pass | 7.8 |
| `compile_fail/sync_type_arity` | pass | 8.1 |
| `compile_fail/sync_unknown_method` | pass | 7.9 |
| `compile_fail/trait_bound_not_satisfied` | pass | 7.9 |
| `compile_fail/trait_default_field_access` | pass | 7.9 |
| `compile_fail/trait_default_missing_required` | pass | 8.0 |
| `compile_fail/trait_default_override_mismatch` | pass | 7.7 |
| `compile_fail/trait_impl_duplicate` | pass | 8.1 |
| `compile_fail/trait_missing_method` | pass | 7.8 |
| `compile_fail/trait_signature_mismatch` | pass | 4.2 |
| `compile_fail/try_error_mismatch` | pass | 8.0 |
| `compile_fail/type_mismatch` | pass | 7.9 |
| `compile_fail/unbound_generic` | pass | 8.1 |
| `compile_fail/unknown_field` | pass | 7.6 |
| `compile_fail/unknown_method` | pass | 8.3 |
| `compile_fail/unsafe_call_unsafe_fn` | pass | 5.4 |
| `compile_fail/unsafe_deref_outside` | pass | 6.4 |
| `compile_fail/unsafe_offset_outside` | pass | 7.8 |
| `compile_fail/unsafe_volatile_outside` | pass | 5.4 |
| `compile_fail/unsafe_write_through_const` | pass | 7.4 |
| `compile_fail/while_let_binding_scope` | pass | 11.0 |
| `compile_fail/while_let_body_type` | pass | 9.0 |
| `compile_fail/while_let_pattern_mismatch` | pass | 8.2 |
| `compile_fail/wrong_arg_count` | pass | 10.7 |
| `probe_compile_fail/const_cycle` | pass | 8.5 |
| `probe_compile_fail/for_iter_modify_root` | pass | 15.3 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 9.0 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 7.9 |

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
