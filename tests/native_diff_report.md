# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `4e4e78d84598e06d…`)
- Started: 2026-12-20T11:37:22+08:00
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

**399/399 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 130 | 130 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 199 | 199 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **399** | **399** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 17.3 |
| `run/alias2` | pass | 20.0 |
| `run/alias3` | pass | 23.6 |
| `run/array_patterns_exhaustive` | pass | 19.9 |
| `run/array_patterns_generics` | pass | 20.2 |
| `run/array_patterns_match` | pass | 20.1 |
| `run/array_patterns_sugar` | pass | 19.8 |
| `run/assoc_types_basic` | pass | 23.8 |
| `run/assoc_types_generic` | pass | 24.3 |
| `run/basic` | pass | 12.8 |
| `run/bool_array` | pass | 9.2 |
| `run/bool_array_edges` | pass | 16.8 |
| `run/bool_array_full` | pass | 43.6 |
| `run/bool_array_oob_read` | pass | 18.6 |
| `run/bool_array_oob_write` | pass | 22.4 |
| `run/bounded_channel_blocking` | pass | 22.0 |
| `run/bounded_channel_capacity_negative` | pass | 8.3 |
| `run/bounded_channel_capacity_zero` | pass | 13.3 |
| `run/bounded_channel_close_recv_panic` | pass | 64.0 |
| `run/bounded_channel_close_send_panic` | pass | 45.4 |
| `run/bounded_channel_closed_try_send_panic` | pass | 18.5 |
| `run/bounded_channel_multi` | pass | 47.9 |
| `run/bounded_channel_recv_closed_panic` | pass | 20.1 |
| `run/bounded_channel_try_send` | pass | 20.0 |
| `run/box_recursive_lists` | pass | 27.8 |
| `run/box_recursive_trees` | pass | 36.3 |
| `run/box_value_semantics` | pass | 27.7 |
| `run/closures_loops` | pass | 15.9 |
| `run/collections` | pass | 18.8 |
| `run/concrete_trait_impl` | pass | 22.3 |
| `run/cond_shortcircuit` | pass | 18.9 |
| `run/cond_shortcircuit_panic` | pass | 13.7 |
| `run/const_lambda` | pass | 17.4 |
| `run/control` | pass | 24.4 |
| `run/dyn_trait_advanced` | pass | 23.1 |
| `run/dyn_trait_basic` | pass | 14.5 |
| `run/dyn_trait_eq_panic` | pass | 12.5 |
| `run/dyn_trait_value_semantics` | pass | 18.4 |
| `run/errors` | pass | 39.8 |
| `run/exit` | pass | 22.3 |
| `run/ffi_abi_aapcs64` | pass | 57.5 |
| `run/ffi_demo` | pass | 50.8 |
| `run/ffi_link_name` | pass | 30.6 |
| `run/filled` | pass | 19.7 |
| `run/flow` | pass | 22.8 |
| `run/functions` | pass | 16.2 |
| `run/game_audio` | pass | 57.4 |
| `run/game_canvas` | pass | 51.0 |
| `run/game_codecs` | pass | 119.0 |
| `run/game_headless` | pass | 114.7 |
| `run/game_input` | pass | 95.0 |
| `run/generic_enum` | pass | 18.5 |
| `run/generic_enum_static` | pass | 29.6 |
| `run/generic_infer` | pass | 18.4 |
| `run/generic_method_generic_fn` | pass | 19.7 |
| `run/generic_methods` | pass | 21.6 |
| `run/generic_trait_methods` | pass | 18.1 |
| `run/generics` | pass | 25.8 |
| `run/generics_more` | pass | 18.0 |
| `run/higher_order_values` | pass | 16.8 |
| `run/if_let` | pass | 25.4 |
| `run/import_main` | pass | 21.8 |
| `run/infer_literals` | pass | 20.5 |
| `run/int_limits` | pass | 16.1 |
| `run/io` | pass | 19.7 |
| `run/iterators_consumers` | pass | 28.0 |
| `run/iterators_core` | pass | 23.7 |
| `run/iterators_for_control` | pass | 12.7 |
| `run/iterators_semantics` | pass | 25.3 |
| `run/json_builtins` | pass | 20.1 |
| `run/large_frame_repro` | pass | 19.0 |
| `run/large_literal_sub` | pass | 18.7 |
| `run/long_slot_ops` | pass | 29.8 |
| `run/main_int` | pass | 30.3 |
| `run/many_params` | pass | 19.2 |
| `run/many_params_methods` | pass | 28.7 |
| `run/many_params_mixed` | pass | 20.0 |
| `run/map_fn` | pass | 24.0 |
| `run/map_panic_lambda` | pass | 10.1 |
| `run/map_struct` | pass | 12.5 |
| `run/match_guard_panic` | pass | 18.7 |
| `run/match_guards` | pass | 31.0 |
| `run/match_neg` | pass | 23.3 |
| `run/match_or_patterns` | pass | 18.5 |
| `run/match_range_patterns` | pass | 18.9 |
| `run/match_struct_patterns` | pass | 26.5 |
| `run/misc` | pass | 20.2 |
| `run/more` | pass | 12.6 |
| `run/oom_filled` | pass | 15.1 |
| `run/panic` | pass | 23.5 |
| `run/print_generic` | pass | 15.7 |
| `run/readme_sample` | pass | 16.7 |
| `run/readme_sample2` | pass | 23.8 |
| `run/reduce_fn` | pass | 20.2 |
| `run/set_basics` | pass | 16.0 |
| `run/set_elements` | pass | 27.7 |
| `run/set_generics_iter` | pass | 23.9 |
| `run/slices` | pass | 20.1 |
| `run/sync_condvar` | pass | 31.5 |
| `run/sync_guards_and_generics` | pass | 21.0 |
| `run/sync_mutex_counter` | pass | 23.3 |
| `run/sync_mutex_deadlock_panic` | pass | 16.2 |
| `run/sync_once` | pass | 37.2 |
| `run/sync_rwlock` | pass | 24.5 |
| `run/sys_builtins` | pass | 68.1 |
| `run/systems_allocator_pool` | pass | 23.2 |
| `run/systems_atomic_cas` | pass | 26.7 |
| `run/systems_atomic_counter` | pass | 16.0 |
| `run/systems_atomic_fence_order` | pass | 75.4 |
| `run/systems_atomic_handles` | pass | 21.8 |
| `run/systems_atomic_widths` | pass | 18.4 |
| `run/systems_layout_queries` | pass | 20.1 |
| `run/systems_panic_assert` | pass | 20.3 |
| `run/systems_panic_handler` | pass | 16.2 |
| `run/systems_panic_oom` | pass | 16.9 |
| `run/systems_ptr_generics` | pass | 18.6 |
| `run/systems_raw_alloc` | pass | 20.0 |
| `run/systems_raw_ptr_basic` | pass | 15.9 |
| `run/systems_raw_ptr_layout` | pass | 23.8 |
| `run/systems_volatile` | pass | 23.9 |
| `run/tcp_repeated_connect` | pass | 16.3 |
| `run/thread_panic` | pass | 23.5 |
| `run/threads` | pass | 29.4 |
| `run/trait_default_methods` | pass | 15.6 |
| `run/traits` | pass | 10.6 |
| `run/traits_generic_more` | pass | 10.2 |
| `run/traits_more` | pass | 9.4 |
| `run/types_order` | pass | 12.6 |
| `run/unbounded_channel_try_send` | pass | 17.3 |
| `run/while_let` | pass | 18.6 |
| `probe/array_copy_call` | pass | 18.4 |
| `probe/array_copy_const` | pass | 16.8 |
| `probe/array_copy_index` | pass | 15.0 |
| `probe/array_copy_push` | pass | 16.9 |
| `probe/array_methods_basic` | pass | 17.1 |
| `probe/array_methods_hof` | pass | 18.7 |
| `probe/array_sort_int` | pass | 14.0 |
| `probe/channel_basic` | pass | 17.5 |
| `probe/channel_bounded` | pass | 15.7 |
| `probe/channel_bounded_capacity_panic` | pass | 22.3 |
| `probe/channel_closed_panic` | pass | 17.0 |
| `probe/clock_epoch` | pass | 61.1 |
| `probe/closure_capture_value` | pass | 14.4 |
| `probe/const_lazy_init` | pass | 17.2 |
| `probe/enum_value_semantics` | pass | 15.5 |
| `probe/eprintln_basic` | pass | 18.0 |
| `probe/eval_order_calls` | pass | 16.8 |
| `probe/float_mod` | pass | 16.0 |
| `probe/float_nan_compare` | pass | 16.5 |
| `probe/float_ops` | pass | 18.2 |
| `probe/float_parse` | pass | 21.8 |
| `probe/float_parse_hex` | pass | 18.1 |
| `probe/float_print` | pass | 16.8 |
| `probe/format_nonliteral` | pass | 13.0 |
| `probe/if_let_panic` | pass | 19.7 |
| `probe/if_let_probe` | pass | 18.4 |
| `probe/int_bounds` | pass | 19.9 |
| `probe/int_float_convert_nan` | pass | 13.2 |
| `probe/int_float_convert_range` | pass | 13.4 |
| `probe/int_float_convert_valid` | pass | 21.4 |
| `probe/int_parse_invalid_msg` | pass | 15.3 |
| `probe/int_parse_overflow` | pass | 16.0 |
| `probe/int_parse_valid` | pass | 16.8 |
| `probe/int_parse_whitespace` | pass | 16.0 |
| `probe/json_shortest_float` | pass | 22.7 |
| `probe/loop_closed_form` | pass | 17.2 |
| `probe/map_value_semantics` | pass | 17.8 |
| `probe/match_exhaustive` | pass | 15.6 |
| `probe/math_functions` | pass | 18.4 |
| `probe/nested_value_semantics` | pass | 19.6 |
| `probe/option_result_flow` | pass | 20.5 |
| `probe/print_eval_order` | pass | 15.7 |
| `probe/runtime_io_edges` | pass | 47.9 |
| `probe/string_core` | pass | 16.0 |
| `probe/string_iteration` | pass | 19.8 |
| `probe/string_methods` | pass | 16.2 |
| `probe/struct_value_semantics` | pass | 19.9 |
| `probe/thread_panic_join` | pass | 21.4 |
| `probe/threads_shared` | pass | 24.0 |
| `probe/trait_default_dispatch` | pass | 17.7 |
| `probe/while_let_probe` | pass | 22.5 |
| `native/args` | pass | 19.4 |
| `native/arith` | pass | 14.6 |
| `native/arrays` | pass | 18.0 |
| `native/consts` | pass | 19.7 |
| `native/control` | pass | 18.5 |
| `native/exit_builtin` | pass | 16.1 |
| `native/exit_code` | pass | 13.3 |
| `native/floats` | pass | 18.5 |
| `native/funcs` | pass | 20.1 |
| `native/panic_assert` | pass | 16.0 |
| `native/panic_div` | pass | 19.2 |
| `native/panic_mod` | pass | 20.4 |
| `native/panic_oob` | pass | 16.5 |
| `native/panic_shift` | pass | 15.4 |
| `native/strings` | pass | 19.9 |
| `compile_fail/allocator_bad_signature` | pass | 9.2 |
| `compile_fail/allocator_missing_method` | pass | 10.1 |
| `compile_fail/ambiguous_trait_method` | pass | 8.3 |
| `compile_fail/array_pattern_duplicate_binding` | pass | 9.5 |
| `compile_fail/array_pattern_element_type` | pass | 10.3 |
| `compile_fail/array_pattern_multiple_rest` | pass | 4.3 |
| `compile_fail/array_pattern_non_array` | pass | 7.9 |
| `compile_fail/array_pattern_non_exhaustive` | pass | 7.5 |
| `compile_fail/array_pattern_open_non_exhaustive` | pass | 8.1 |
| `compile_fail/array_pattern_unreachable` | pass | 10.0 |
| `compile_fail/assoc_bound_not_satisfied` | pass | 10.3 |
| `compile_fail/assoc_duplicate_impl_type` | pass | 7.0 |
| `compile_fail/assoc_missing_impl_type` | pass | 8.4 |
| `compile_fail/assoc_projection_no_impl` | pass | 7.2 |
| `compile_fail/assoc_projection_recursive` | pass | 8.8 |
| `compile_fail/assoc_projection_unconstrained` | pass | 7.2 |
| `compile_fail/assoc_signature_mismatch` | pass | 9.2 |
| `compile_fail/assoc_unknown_impl_type` | pass | 6.9 |
| `compile_fail/atomic_bool_fetch_add` | pass | 8.4 |
| `compile_fail/atomic_cas_failure_release` | pass | 5.6 |
| `compile_fail/atomic_cas_failure_stronger` | pass | 7.4 |
| `compile_fail/atomic_const_init` | pass | 8.6 |
| `compile_fail/atomic_format_forbidden` | pass | 7.2 |
| `compile_fail/atomic_invalid_ordering_value` | pass | 9.0 |
| `compile_fail/atomic_load_release` | pass | 6.5 |
| `compile_fail/atomic_new_wrong_value` | pass | 9.3 |
| `compile_fail/atomic_ordering_type_mismatch` | pass | 12.8 |
| `compile_fail/atomic_store_acquire` | pass | 7.0 |
| `compile_fail/atomic_unknown_method` | pass | 7.0 |
| `compile_fail/bool_nonexhaustive` | pass | 9.1 |
| `compile_fail/box_bad_method` | pass | 10.1 |
| `compile_fail/box_const_set` | pass | 5.8 |
| `compile_fail/box_get_mismatch` | pass | 7.8 |
| `compile_fail/box_infer_payload` | pass | 10.0 |
| `compile_fail/box_new_wrong_payload` | pass | 8.5 |
| `compile_fail/box_set_immutable` | pass | 9.6 |
| `compile_fail/box_set_mismatch` | pass | 6.6 |
| `compile_fail/break_outside_loop` | pass | 9.5 |
| `compile_fail/captured_mutation` | pass | 8.1 |
| `compile_fail/cast_invalid` | pass | 7.2 |
| `compile_fail/duplicate_function` | pass | 6.9 |
| `compile_fail/duplicate_method` | pass | 8.0 |
| `compile_fail/duplicate_type` | pass | 8.2 |
| `compile_fail/dyn_assoc_type_not_object_safe` | pass | 7.8 |
| `compile_fail/dyn_coerce_not_impl` | pass | 8.0 |
| `compile_fail/dyn_generic_method` | pass | 7.9 |
| `compile_fail/dyn_inherent_method` | pass | 7.7 |
| `compile_fail/dyn_non_trait` | pass | 4.0 |
| `compile_fail/dyn_order` | pass | 5.3 |
| `compile_fail/dyn_receiver_mutation` | pass | 6.9 |
| `compile_fail/dyn_self_param` | pass | 7.8 |
| `compile_fail/dyn_self_return` | pass | 8.0 |
| `compile_fail/dyn_static_call` | pass | 7.7 |
| `compile_fail/dyn_static_decl` | pass | 3.9 |
| `compile_fail/dyn_trait_as_type` | pass | 5.4 |
| `compile_fail/dyn_unknown_trait` | pass | 7.0 |
| `compile_fail/expr_depth_too_deep` | pass | 35.0 |
| `compile_fail/extern_abi_empty` | pass | 6.0 |
| `compile_fail/extern_abi_unknown` | pass | 6.4 |
| `compile_fail/extern_abi_win64` | pass | 7.6 |
| `compile_fail/extern_body` | pass | 7.9 |
| `compile_fail/for_over_map` | pass | 7.9 |
| `compile_fail/format_too_few` | pass | 8.3 |
| `compile_fail/format_too_many` | pass | 7.6 |
| `compile_fail/format_unmatched_brace` | pass | 8.1 |
| `compile_fail/function_field_equality` | pass | 10.4 |
| `compile_fail/function_value_mismatch` | pass | 9.5 |
| `compile_fail/generic_impl_bound` | pass | 8.2 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 10.1 |
| `compile_fail/generic_method_unbound` | pass | 9.5 |
| `compile_fail/generic_trait_method_arg_mismatch` | pass | 8.0 |
| `compile_fail/generic_trait_method_bound_not_satisfied` | pass | 10.8 |
| `compile_fail/generic_trait_method_impl_mismatch` | pass | 9.5 |
| `compile_fail/global_allocator_bad_signature` | pass | 8.3 |
| `compile_fail/global_allocator_duplicate` | pass | 12.3 |
| `compile_fail/global_allocator_missing_impl` | pass | 11.8 |
| `compile_fail/if_let_binding_scope` | pass | 12.0 |
| `compile_fail/if_let_else_binding_scope` | pass | 11.9 |
| `compile_fail/if_let_never_scrutinee` | pass | 12.1 |
| `compile_fail/if_let_no_else_value` | pass | 12.0 |
| `compile_fail/if_let_or_pattern_binding` | pass | 7.9 |
| `compile_fail/if_let_pattern_mismatch` | pass | 8.2 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 7.9 |
| `compile_fail/if_let_type_mismatch` | pass | 5.3 |
| `compile_fail/if_without_else_value` | pass | 7.6 |
| `compile_fail/immutable_assignment` | pass | 8.2 |
| `compile_fail/iterator_chain_mismatch` | pass | 7.7 |
| `compile_fail/iterator_collect_wrong_type` | pass | 5.9 |
| `compile_fail/iterator_filter_non_bool` | pass | 8.2 |
| `compile_fail/iterator_for_non_iterable` | pass | 7.8 |
| `compile_fail/iterator_map_wrong_type` | pass | 8.3 |
| `compile_fail/iterator_next_immutable` | pass | 7.7 |
| `compile_fail/iterator_next_temporary` | pass | 8.0 |
| `compile_fail/iterator_type_arity` | pass | 8.9 |
| `compile_fail/iterator_unknown_method` | pass | 11.7 |
| `compile_fail/iterator_zip_non_iterator` | pass | 7.8 |
| `compile_fail/lambda_return_mismatch` | pass | 7.6 |
| `compile_fail/layout_generic_size_of` | pass | 8.0 |
| `compile_fail/layout_offset_non_struct` | pass | 7.9 |
| `compile_fail/link_name_duplicate` | pass | 8.1 |
| `compile_fail/link_name_empty` | pass | 7.9 |
| `compile_fail/link_name_missing_arg` | pass | 7.8 |
| `compile_fail/link_name_non_extern` | pass | 8.3 |
| `compile_fail/link_name_non_string` | pass | 8.5 |
| `compile_fail/link_name_on_impl` | pass | 6.0 |
| `compile_fail/link_name_on_test` | pass | 9.6 |
| `compile_fail/link_name_on_trait` | pass | 7.7 |
| `compile_fail/map_bad_key` | pass | 8.5 |
| `compile_fail/match_after_catchall` | pass | 11.9 |
| `compile_fail/match_guard_after_catchall` | pass | 12.0 |
| `compile_fail/match_guard_nonexhaustive` | pass | 12.0 |
| `compile_fail/match_guard_partial` | pass | 10.8 |
| `compile_fail/match_guard_type` | pass | 8.2 |
| `compile_fail/match_or_nested_binding` | pass | 8.1 |
| `compile_fail/match_or_pattern_bindings` | pass | 10.5 |
| `compile_fail/match_range_empty` | pass | 9.6 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 7.9 |
| `compile_fail/match_range_non_int` | pass | 8.1 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 10.4 |
| `compile_fail/match_range_non_literal` | pass | 9.6 |
| `compile_fail/match_range_nonexhaustive` | pass | 12.3 |
| `compile_fail/match_range_or_binding` | pass | 12.1 |
| `compile_fail/match_range_reversed` | pass | 12.0 |
| `compile_fail/match_struct_after_catchall` | pass | 12.1 |
| `compile_fail/match_struct_binding_immutable` | pass | 7.8 |
| `compile_fail/match_struct_binding_scope` | pass | 12.1 |
| `compile_fail/match_struct_duplicate_field` | pass | 11.9 |
| `compile_fail/match_struct_missing_field` | pass | 12.1 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 11.8 |
| `compile_fail/match_struct_non_struct` | pass | 11.9 |
| `compile_fail/match_struct_nonexhaustive` | pass | 12.0 |
| `compile_fail/match_struct_or_binding` | pass | 4.5 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 4.2 |
| `compile_fail/match_struct_unknown_field` | pass | 7.3 |
| `compile_fail/match_struct_wrong_type` | pass | 6.9 |
| `compile_fail/missing_return` | pass | 6.3 |
| `compile_fail/missing_trait_bound` | pass | 12.4 |
| `compile_fail/mutate_during_iteration` | pass | 9.5 |
| `compile_fail/nested_nonexhaustive` | pass | 8.0 |
| `compile_fail/none_unbound` | pass | 10.1 |
| `compile_fail/nonexhaustive_match` | pass | 9.5 |
| `compile_fail/panic_handler_bad_param` | pass | 5.7 |
| `compile_fail/panic_handler_duplicate` | pass | 7.1 |
| `compile_fail/panic_handler_not_fn` | pass | 6.8 |
| `compile_fail/panic_handler_wrong_return` | pass | 5.1 |
| `compile_fail/print_function` | pass | 9.5 |
| `compile_fail/ptr_method_on_non_pointer` | pass | 9.5 |
| `compile_fail/range_outside_for` | pass | 6.2 |
| `compile_fail/raw_alloc_outside_unsafe` | pass | 6.8 |
| `compile_fail/recursive_alias` | pass | 9.5 |
| `compile_fail/recursive_alias_struct` | pass | 6.4 |
| `compile_fail/recursive_enum_payload` | pass | 9.5 |
| `compile_fail/recursive_struct` | pass | 6.4 |
| `compile_fail/recursive_struct_array` | pass | 9.5 |
| `compile_fail/repr_conflict` | pass | 6.5 |
| `compile_fail/reserved_alias_name` | pass | 10.5 |
| `compile_fail/reserved_struct_name` | pass | 9.6 |
| `compile_fail/reserved_type_param` | pass | 8.0 |
| `compile_fail/return_in_const` | pass | 8.0 |
| `compile_fail/set_bad_element_atomic` | pass | 7.8 |
| `compile_fail/set_bad_element_function` | pass | 7.9 |
| `compile_fail/set_bad_element_iterator` | pass | 8.0 |
| `compile_fail/set_bad_element_struct` | pass | 8.0 |
| `compile_fail/set_eq_non_set` | pass | 4.0 |
| `compile_fail/set_immutable_insert` | pass | 7.9 |
| `compile_fail/set_insert_arg_type` | pass | 8.0 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 8.0 |
| `compile_fail/static_via_instance` | pass | 7.7 |
| `compile_fail/sync_condvar_wait_type` | pass | 8.0 |
| `compile_fail/sync_format_unsupported` | pass | 4.3 |
| `compile_fail/sync_generic_misuse` | pass | 8.0 |
| `compile_fail/sync_guard_eq` | pass | 7.9 |
| `compile_fail/sync_immutable_guard_set` | pass | 5.0 |
| `compile_fail/sync_once_closure_return` | pass | 7.7 |
| `compile_fail/sync_payload_type_mismatch` | pass | 21.4 |
| `compile_fail/sync_rwreadguard_set` | pass | 9.6 |
| `compile_fail/sync_type_arity` | pass | 8.0 |
| `compile_fail/sync_unknown_method` | pass | 6.3 |
| `compile_fail/trait_bound_not_satisfied` | pass | 9.6 |
| `compile_fail/trait_default_field_access` | pass | 8.8 |
| `compile_fail/trait_default_missing_required` | pass | 11.1 |
| `compile_fail/trait_default_override_mismatch` | pass | 6.0 |
| `compile_fail/trait_impl_duplicate` | pass | 10.0 |
| `compile_fail/trait_missing_method` | pass | 5.9 |
| `compile_fail/trait_signature_mismatch` | pass | 10.1 |
| `compile_fail/try_error_mismatch` | pass | 7.0 |
| `compile_fail/type_mismatch` | pass | 5.8 |
| `compile_fail/unbound_generic` | pass | 7.1 |
| `compile_fail/unknown_field` | pass | 15.6 |
| `compile_fail/unknown_method` | pass | 8.3 |
| `compile_fail/unsafe_call_unsafe_fn` | pass | 12.0 |
| `compile_fail/unsafe_deref_outside` | pass | 11.9 |
| `compile_fail/unsafe_offset_outside` | pass | 12.0 |
| `compile_fail/unsafe_volatile_outside` | pass | 12.0 |
| `compile_fail/unsafe_write_through_const` | pass | 9.0 |
| `compile_fail/while_let_binding_scope` | pass | 7.0 |
| `compile_fail/while_let_body_type` | pass | 12.0 |
| `compile_fail/while_let_pattern_mismatch` | pass | 7.8 |
| `compile_fail/wrong_arg_count` | pass | 8.1 |
| `probe_compile_fail/const_cycle` | pass | 8.1 |
| `probe_compile_fail/for_iter_modify_root` | pass | 8.2 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 7.9 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 8.3 |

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
