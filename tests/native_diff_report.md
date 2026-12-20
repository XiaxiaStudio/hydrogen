# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 1.1.0` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `401366fd1aca16e7…`)
- Started: 2026-12-20T17:52:56+08:00
- Harness: `python3 tests/native_diff.py --write-report`

## 1. Semantics of this audit

The C++ backend was removed in 0.5.0-dev; the native ARM64 backend is the **only**
backend. This script therefore does **not** build or compare against a C++ reference
implementation. Its oracle is the commit's frozen golden files:

- `tests/run/<name>.hydro` vs `.out` / `.exit` / `.err` (golden outputs recorded before
  the custom reference backend was removed);
- `tests/native_probes/<name>.hydro` vs `.out` / `.exit` / `.err`;
- `tests/native/<name>.hydro` vs `.out` / `.exit` / `.err`;
- `tests/compile_fail/` and `tests/native_probes/compile_fail/` vs `.err` substrings.

It is a frozen-golden regression audit, not a live differential comparison against a
second implementation. A pass means the native-only compiler reproduces the frozen
observable behavior for every selected case.

## 2. Summary

**403/403 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 134 | 134 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 199 | 199 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **403** | **403** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 5.0 |
| `run/alias2` | pass | 4.8 |
| `run/alias3` | pass | 4.9 |
| `run/array_patterns_exhaustive` | pass | 5.8 |
| `run/array_patterns_generics` | pass | 5.2 |
| `run/array_patterns_match` | pass | 5.5 |
| `run/array_patterns_sugar` | pass | 8.1 |
| `run/assoc_types_basic` | pass | 5.5 |
| `run/assoc_types_generic` | pass | 5.8 |
| `run/basic` | pass | 5.1 |
| `run/bool_array` | pass | 4.8 |
| `run/bool_array_edges` | pass | 10.6 |
| `run/bool_array_full` | pass | 9.9 |
| `run/bool_array_oob_read` | pass | 4.7 |
| `run/bool_array_oob_write` | pass | 4.7 |
| `run/bounded_channel_blocking` | pass | 4.9 |
| `run/bounded_channel_capacity_negative` | pass | 4.6 |
| `run/bounded_channel_capacity_zero` | pass | 4.9 |
| `run/bounded_channel_close_recv_panic` | pass | 25.3 |
| `run/bounded_channel_close_send_panic` | pass | 25.2 |
| `run/bounded_channel_closed_try_send_panic` | pass | 4.7 |
| `run/bounded_channel_multi` | pass | 6.2 |
| `run/bounded_channel_recv_closed_panic` | pass | 6.3 |
| `run/bounded_channel_try_send` | pass | 7.5 |
| `run/box_recursive_lists` | pass | 5.9 |
| `run/box_recursive_trees` | pass | 5.9 |
| `run/box_value_semantics` | pass | 6.5 |
| `run/closures_loops` | pass | 4.4 |
| `run/collections` | pass | 4.6 |
| `run/concrete_trait_impl` | pass | 4.2 |
| `run/cond_shortcircuit` | pass | 4.3 |
| `run/cond_shortcircuit_panic` | pass | 4.3 |
| `run/const_lambda` | pass | 4.5 |
| `run/control` | pass | 5.5 |
| `run/dyn_trait_advanced` | pass | 7.0 |
| `run/dyn_trait_basic` | pass | 6.0 |
| `run/dyn_trait_eq_panic` | pass | 4.4 |
| `run/dyn_trait_value_semantics` | pass | 5.9 |
| `run/errors` | pass | 4.8 |
| `run/exit` | pass | 4.1 |
| `run/ffi_abi_aapcs64` | pass | 15.3 |
| `run/ffi_demo` | pass | 16.2 |
| `run/ffi_link_name` | pass | 14.9 |
| `run/filled` | pass | 4.2 |
| `run/flow` | pass | 4.6 |
| `run/functions` | pass | 4.6 |
| `run/game_audio` | pass | 36.3 |
| `run/game_canvas` | pass | 34.0 |
| `run/game_codecs` | pass | 60.0 |
| `run/game_headless` | pass | 35.7 |
| `run/game_input` | pass | 31.5 |
| `run/generic_enum` | pass | 4.6 |
| `run/generic_enum_static` | pass | 4.5 |
| `run/generic_infer` | pass | 4.4 |
| `run/generic_method_generic_fn` | pass | 5.1 |
| `run/generic_methods` | pass | 4.9 |
| `run/generic_trait_methods` | pass | 5.0 |
| `run/generics` | pass | 5.0 |
| `run/generics_more` | pass | 4.5 |
| `run/higher_order_values` | pass | 4.5 |
| `run/if_let` | pass | 6.1 |
| `run/import_main` | pass | 5.0 |
| `run/infer_literals` | pass | 4.2 |
| `run/int_limits` | pass | 4.1 |
| `run/io` | pass | 7.1 |
| `run/iterators_consumers` | pass | 6.4 |
| `run/iterators_core` | pass | 5.9 |
| `run/iterators_for_control` | pass | 5.3 |
| `run/iterators_semantics` | pass | 6.7 |
| `run/json_builtins` | pass | 5.0 |
| `run/large_frame_repro` | pass | 4.7 |
| `run/large_literal_sub` | pass | 4.4 |
| `run/long_slot_ops` | pass | 4.4 |
| `run/main_int` | pass | 4.1 |
| `run/many_params` | pass | 5.4 |
| `run/many_params_methods` | pass | 4.8 |
| `run/many_params_mixed` | pass | 5.4 |
| `run/map_fn` | pass | 4.2 |
| `run/map_panic_lambda` | pass | 4.2 |
| `run/map_struct` | pass | 4.4 |
| `run/match_guard_panic` | pass | 4.2 |
| `run/match_guards` | pass | 5.7 |
| `run/match_neg` | pass | 5.0 |
| `run/match_or_patterns` | pass | 5.4 |
| `run/match_range_patterns` | pass | 5.6 |
| `run/match_struct_patterns` | pass | 6.7 |
| `run/misc` | pass | 4.9 |
| `run/more` | pass | 4.7 |
| `run/oom_filled` | pass | 4.2 |
| `run/panic` | pass | 4.1 |
| `run/print_generic` | pass | 4.1 |
| `run/readme_sample` | pass | 4.6 |
| `run/readme_sample2` | pass | 4.5 |
| `run/reduce_fn` | pass | 4.1 |
| `run/set_basics` | pass | 4.7 |
| `run/set_elements` | pass | 5.5 |
| `run/set_generics_iter` | pass | 5.0 |
| `run/slices` | pass | 4.2 |
| `run/stdlib_datetime` | pass | 8.2 |
| `run/stdlib_httpc` | pass | 12.4 |
| `run/stdlib_log` | pass | 7.5 |
| `run/stdlib_regex` | pass | 16.3 |
| `run/sync_condvar` | pass | 8.2 |
| `run/sync_guards_and_generics` | pass | 6.3 |
| `run/sync_mutex_counter` | pass | 5.1 |
| `run/sync_mutex_deadlock_panic` | pass | 4.4 |
| `run/sync_once` | pass | 19.7 |
| `run/sync_rwlock` | pass | 5.2 |
| `run/sys_builtins` | pass | 35.8 |
| `run/systems_allocator_pool` | pass | 5.1 |
| `run/systems_atomic_cas` | pass | 5.2 |
| `run/systems_atomic_counter` | pass | 4.7 |
| `run/systems_atomic_fence_order` | pass | 25.0 |
| `run/systems_atomic_handles` | pass | 5.2 |
| `run/systems_atomic_widths` | pass | 4.8 |
| `run/systems_layout_queries` | pass | 4.5 |
| `run/systems_panic_assert` | pass | 4.1 |
| `run/systems_panic_handler` | pass | 4.0 |
| `run/systems_panic_oom` | pass | 4.6 |
| `run/systems_ptr_generics` | pass | 5.3 |
| `run/systems_raw_alloc` | pass | 4.9 |
| `run/systems_raw_ptr_basic` | pass | 4.6 |
| `run/systems_raw_ptr_layout` | pass | 4.7 |
| `run/systems_volatile` | pass | 4.3 |
| `run/tcp_repeated_connect` | pass | 4.4 |
| `run/thread_panic` | pass | 4.2 |
| `run/threads` | pass | 4.6 |
| `run/trait_default_methods` | pass | 6.5 |
| `run/traits` | pass | 4.5 |
| `run/traits_generic_more` | pass | 4.4 |
| `run/traits_more` | pass | 4.5 |
| `run/types_order` | pass | 4.5 |
| `run/unbounded_channel_try_send` | pass | 4.3 |
| `run/while_let` | pass | 4.9 |
| `probe/array_copy_call` | pass | 4.3 |
| `probe/array_copy_const` | pass | 4.2 |
| `probe/array_copy_index` | pass | 4.2 |
| `probe/array_copy_push` | pass | 4.2 |
| `probe/array_methods_basic` | pass | 4.5 |
| `probe/array_methods_hof` | pass | 4.2 |
| `probe/array_sort_int` | pass | 4.3 |
| `probe/channel_basic` | pass | 4.3 |
| `probe/channel_bounded` | pass | 4.5 |
| `probe/channel_bounded_capacity_panic` | pass | 4.1 |
| `probe/channel_closed_panic` | pass | 4.3 |
| `probe/clock_epoch` | pass | 44.3 |
| `probe/closure_capture_value` | pass | 4.5 |
| `probe/const_lazy_init` | pass | 4.2 |
| `probe/enum_value_semantics` | pass | 4.3 |
| `probe/eprintln_basic` | pass | 4.3 |
| `probe/eval_order_calls` | pass | 4.5 |
| `probe/float_mod` | pass | 4.3 |
| `probe/float_nan_compare` | pass | 4.2 |
| `probe/float_ops` | pass | 4.4 |
| `probe/float_parse` | pass | 4.6 |
| `probe/float_parse_hex` | pass | 4.4 |
| `probe/float_print` | pass | 4.3 |
| `probe/format_nonliteral` | pass | 4.1 |
| `probe/if_let_panic` | pass | 4.3 |
| `probe/if_let_probe` | pass | 4.8 |
| `probe/int_bounds` | pass | 4.3 |
| `probe/int_float_convert_nan` | pass | 4.3 |
| `probe/int_float_convert_range` | pass | 4.2 |
| `probe/int_float_convert_valid` | pass | 4.2 |
| `probe/int_parse_invalid_msg` | pass | 4.2 |
| `probe/int_parse_overflow` | pass | 4.0 |
| `probe/int_parse_valid` | pass | 4.4 |
| `probe/int_parse_whitespace` | pass | 4.1 |
| `probe/json_shortest_float` | pass | 6.2 |
| `probe/loop_closed_form` | pass | 4.6 |
| `probe/map_value_semantics` | pass | 4.5 |
| `probe/match_exhaustive` | pass | 4.3 |
| `probe/math_functions` | pass | 4.1 |
| `probe/nested_value_semantics` | pass | 5.5 |
| `probe/option_result_flow` | pass | 4.4 |
| `probe/print_eval_order` | pass | 4.4 |
| `probe/runtime_io_edges` | pass | 6.7 |
| `probe/string_core` | pass | 4.4 |
| `probe/string_iteration` | pass | 4.0 |
| `probe/string_methods` | pass | 4.4 |
| `probe/struct_value_semantics` | pass | 4.4 |
| `probe/thread_panic_join` | pass | 4.2 |
| `probe/threads_shared` | pass | 4.7 |
| `probe/trait_default_dispatch` | pass | 5.0 |
| `probe/while_let_probe` | pass | 4.9 |
| `native/args` | pass | 4.2 |
| `native/arith` | pass | 4.3 |
| `native/arrays` | pass | 4.6 |
| `native/consts` | pass | 4.2 |
| `native/control` | pass | 4.3 |
| `native/exit_builtin` | pass | 4.1 |
| `native/exit_code` | pass | 4.2 |
| `native/floats` | pass | 4.3 |
| `native/funcs` | pass | 4.5 |
| `native/panic_assert` | pass | 4.0 |
| `native/panic_div` | pass | 4.2 |
| `native/panic_mod` | pass | 4.2 |
| `native/panic_oob` | pass | 4.3 |
| `native/panic_shift` | pass | 4.2 |
| `native/strings` | pass | 4.7 |
| `compile_fail/allocator_bad_signature` | pass | 1.7 |
| `compile_fail/allocator_missing_method` | pass | 1.6 |
| `compile_fail/ambiguous_trait_method` | pass | 1.9 |
| `compile_fail/array_pattern_duplicate_binding` | pass | 1.9 |
| `compile_fail/array_pattern_element_type` | pass | 1.7 |
| `compile_fail/array_pattern_multiple_rest` | pass | 1.6 |
| `compile_fail/array_pattern_non_array` | pass | 1.5 |
| `compile_fail/array_pattern_non_exhaustive` | pass | 1.6 |
| `compile_fail/array_pattern_open_non_exhaustive` | pass | 1.5 |
| `compile_fail/array_pattern_unreachable` | pass | 1.6 |
| `compile_fail/assoc_bound_not_satisfied` | pass | 1.5 |
| `compile_fail/assoc_duplicate_impl_type` | pass | 1.5 |
| `compile_fail/assoc_missing_impl_type` | pass | 1.5 |
| `compile_fail/assoc_projection_no_impl` | pass | 1.4 |
| `compile_fail/assoc_projection_recursive` | pass | 1.4 |
| `compile_fail/assoc_projection_unconstrained` | pass | 1.4 |
| `compile_fail/assoc_signature_mismatch` | pass | 1.4 |
| `compile_fail/assoc_unknown_impl_type` | pass | 1.5 |
| `compile_fail/atomic_bool_fetch_add` | pass | 1.5 |
| `compile_fail/atomic_cas_failure_release` | pass | 1.4 |
| `compile_fail/atomic_cas_failure_stronger` | pass | 1.5 |
| `compile_fail/atomic_const_init` | pass | 1.4 |
| `compile_fail/atomic_format_forbidden` | pass | 1.5 |
| `compile_fail/atomic_invalid_ordering_value` | pass | 1.7 |
| `compile_fail/atomic_load_release` | pass | 1.6 |
| `compile_fail/atomic_new_wrong_value` | pass | 1.5 |
| `compile_fail/atomic_ordering_type_mismatch` | pass | 1.5 |
| `compile_fail/atomic_store_acquire` | pass | 1.4 |
| `compile_fail/atomic_unknown_method` | pass | 1.6 |
| `compile_fail/bool_nonexhaustive` | pass | 1.4 |
| `compile_fail/box_bad_method` | pass | 1.4 |
| `compile_fail/box_const_set` | pass | 1.5 |
| `compile_fail/box_get_mismatch` | pass | 1.4 |
| `compile_fail/box_infer_payload` | pass | 1.5 |
| `compile_fail/box_new_wrong_payload` | pass | 1.4 |
| `compile_fail/box_set_immutable` | pass | 1.4 |
| `compile_fail/box_set_mismatch` | pass | 1.4 |
| `compile_fail/break_outside_loop` | pass | 1.4 |
| `compile_fail/captured_mutation` | pass | 1.4 |
| `compile_fail/cast_invalid` | pass | 1.5 |
| `compile_fail/duplicate_function` | pass | 1.4 |
| `compile_fail/duplicate_method` | pass | 1.5 |
| `compile_fail/duplicate_type` | pass | 1.5 |
| `compile_fail/dyn_assoc_type_not_object_safe` | pass | 1.5 |
| `compile_fail/dyn_coerce_not_impl` | pass | 1.7 |
| `compile_fail/dyn_generic_method` | pass | 2.2 |
| `compile_fail/dyn_inherent_method` | pass | 1.9 |
| `compile_fail/dyn_non_trait` | pass | 1.8 |
| `compile_fail/dyn_order` | pass | 1.8 |
| `compile_fail/dyn_receiver_mutation` | pass | 1.8 |
| `compile_fail/dyn_self_param` | pass | 1.7 |
| `compile_fail/dyn_self_return` | pass | 1.6 |
| `compile_fail/dyn_static_call` | pass | 1.5 |
| `compile_fail/dyn_static_decl` | pass | 1.4 |
| `compile_fail/dyn_trait_as_type` | pass | 1.4 |
| `compile_fail/dyn_unknown_trait` | pass | 1.4 |
| `compile_fail/expr_depth_too_deep` | pass | 13.9 |
| `compile_fail/extern_abi_empty` | pass | 1.7 |
| `compile_fail/extern_abi_unknown` | pass | 1.5 |
| `compile_fail/extern_abi_win64` | pass | 1.4 |
| `compile_fail/extern_body` | pass | 1.4 |
| `compile_fail/for_over_map` | pass | 1.4 |
| `compile_fail/format_too_few` | pass | 1.5 |
| `compile_fail/format_too_many` | pass | 1.5 |
| `compile_fail/format_unmatched_brace` | pass | 1.6 |
| `compile_fail/function_field_equality` | pass | 1.7 |
| `compile_fail/function_value_mismatch` | pass | 1.7 |
| `compile_fail/generic_impl_bound` | pass | 1.6 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 1.5 |
| `compile_fail/generic_method_unbound` | pass | 1.5 |
| `compile_fail/generic_trait_method_arg_mismatch` | pass | 1.5 |
| `compile_fail/generic_trait_method_bound_not_satisfied` | pass | 1.6 |
| `compile_fail/generic_trait_method_impl_mismatch` | pass | 1.5 |
| `compile_fail/global_allocator_bad_signature` | pass | 1.4 |
| `compile_fail/global_allocator_duplicate` | pass | 1.5 |
| `compile_fail/global_allocator_missing_impl` | pass | 1.4 |
| `compile_fail/if_let_binding_scope` | pass | 1.5 |
| `compile_fail/if_let_else_binding_scope` | pass | 1.5 |
| `compile_fail/if_let_never_scrutinee` | pass | 1.4 |
| `compile_fail/if_let_no_else_value` | pass | 1.5 |
| `compile_fail/if_let_or_pattern_binding` | pass | 1.4 |
| `compile_fail/if_let_pattern_mismatch` | pass | 1.4 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 1.4 |
| `compile_fail/if_let_type_mismatch` | pass | 1.5 |
| `compile_fail/if_without_else_value` | pass | 1.4 |
| `compile_fail/immutable_assignment` | pass | 1.4 |
| `compile_fail/iterator_chain_mismatch` | pass | 1.4 |
| `compile_fail/iterator_collect_wrong_type` | pass | 1.5 |
| `compile_fail/iterator_filter_non_bool` | pass | 1.6 |
| `compile_fail/iterator_for_non_iterable` | pass | 1.6 |
| `compile_fail/iterator_map_wrong_type` | pass | 1.6 |
| `compile_fail/iterator_next_immutable` | pass | 1.5 |
| `compile_fail/iterator_next_temporary` | pass | 1.5 |
| `compile_fail/iterator_type_arity` | pass | 1.4 |
| `compile_fail/iterator_unknown_method` | pass | 1.5 |
| `compile_fail/iterator_zip_non_iterator` | pass | 1.5 |
| `compile_fail/lambda_return_mismatch` | pass | 1.5 |
| `compile_fail/layout_generic_size_of` | pass | 1.4 |
| `compile_fail/layout_offset_non_struct` | pass | 1.5 |
| `compile_fail/link_name_duplicate` | pass | 1.3 |
| `compile_fail/link_name_empty` | pass | 1.3 |
| `compile_fail/link_name_missing_arg` | pass | 1.4 |
| `compile_fail/link_name_non_extern` | pass | 1.3 |
| `compile_fail/link_name_non_string` | pass | 1.4 |
| `compile_fail/link_name_on_impl` | pass | 1.5 |
| `compile_fail/link_name_on_test` | pass | 1.4 |
| `compile_fail/link_name_on_trait` | pass | 1.4 |
| `compile_fail/map_bad_key` | pass | 1.4 |
| `compile_fail/match_after_catchall` | pass | 1.3 |
| `compile_fail/match_guard_after_catchall` | pass | 1.4 |
| `compile_fail/match_guard_nonexhaustive` | pass | 1.4 |
| `compile_fail/match_guard_partial` | pass | 1.4 |
| `compile_fail/match_guard_type` | pass | 1.4 |
| `compile_fail/match_or_nested_binding` | pass | 1.3 |
| `compile_fail/match_or_pattern_bindings` | pass | 1.4 |
| `compile_fail/match_range_empty` | pass | 1.5 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 1.3 |
| `compile_fail/match_range_non_int` | pass | 1.4 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 1.6 |
| `compile_fail/match_range_non_literal` | pass | 1.4 |
| `compile_fail/match_range_nonexhaustive` | pass | 1.4 |
| `compile_fail/match_range_or_binding` | pass | 1.4 |
| `compile_fail/match_range_reversed` | pass | 1.4 |
| `compile_fail/match_struct_after_catchall` | pass | 1.4 |
| `compile_fail/match_struct_binding_immutable` | pass | 1.5 |
| `compile_fail/match_struct_binding_scope` | pass | 1.4 |
| `compile_fail/match_struct_duplicate_field` | pass | 1.5 |
| `compile_fail/match_struct_missing_field` | pass | 1.4 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 1.4 |
| `compile_fail/match_struct_non_struct` | pass | 1.5 |
| `compile_fail/match_struct_nonexhaustive` | pass | 1.5 |
| `compile_fail/match_struct_or_binding` | pass | 1.5 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 1.5 |
| `compile_fail/match_struct_unknown_field` | pass | 1.4 |
| `compile_fail/match_struct_wrong_type` | pass | 1.5 |
| `compile_fail/missing_return` | pass | 1.5 |
| `compile_fail/missing_trait_bound` | pass | 1.5 |
| `compile_fail/mutate_during_iteration` | pass | 1.5 |
| `compile_fail/nested_nonexhaustive` | pass | 1.4 |
| `compile_fail/none_unbound` | pass | 1.5 |
| `compile_fail/nonexhaustive_match` | pass | 1.5 |
| `compile_fail/panic_handler_bad_param` | pass | 1.4 |
| `compile_fail/panic_handler_duplicate` | pass | 1.4 |
| `compile_fail/panic_handler_not_fn` | pass | 1.4 |
| `compile_fail/panic_handler_wrong_return` | pass | 1.3 |
| `compile_fail/print_function` | pass | 1.5 |
| `compile_fail/ptr_method_on_non_pointer` | pass | 1.5 |
| `compile_fail/range_outside_for` | pass | 1.3 |
| `compile_fail/raw_alloc_outside_unsafe` | pass | 1.4 |
| `compile_fail/recursive_alias` | pass | 1.4 |
| `compile_fail/recursive_alias_struct` | pass | 1.3 |
| `compile_fail/recursive_enum_payload` | pass | 1.4 |
| `compile_fail/recursive_struct` | pass | 1.4 |
| `compile_fail/recursive_struct_array` | pass | 1.3 |
| `compile_fail/repr_conflict` | pass | 1.4 |
| `compile_fail/reserved_alias_name` | pass | 1.3 |
| `compile_fail/reserved_struct_name` | pass | 1.4 |
| `compile_fail/reserved_type_param` | pass | 1.5 |
| `compile_fail/return_in_const` | pass | 1.5 |
| `compile_fail/set_bad_element_atomic` | pass | 1.4 |
| `compile_fail/set_bad_element_function` | pass | 1.4 |
| `compile_fail/set_bad_element_iterator` | pass | 1.4 |
| `compile_fail/set_bad_element_struct` | pass | 1.4 |
| `compile_fail/set_eq_non_set` | pass | 1.4 |
| `compile_fail/set_immutable_insert` | pass | 1.4 |
| `compile_fail/set_insert_arg_type` | pass | 1.4 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 1.5 |
| `compile_fail/static_via_instance` | pass | 1.5 |
| `compile_fail/sync_condvar_wait_type` | pass | 1.5 |
| `compile_fail/sync_format_unsupported` | pass | 1.5 |
| `compile_fail/sync_generic_misuse` | pass | 1.4 |
| `compile_fail/sync_guard_eq` | pass | 1.4 |
| `compile_fail/sync_immutable_guard_set` | pass | 1.4 |
| `compile_fail/sync_once_closure_return` | pass | 1.5 |
| `compile_fail/sync_payload_type_mismatch` | pass | 1.5 |
| `compile_fail/sync_rwreadguard_set` | pass | 1.4 |
| `compile_fail/sync_type_arity` | pass | 1.3 |
| `compile_fail/sync_unknown_method` | pass | 1.5 |
| `compile_fail/trait_bound_not_satisfied` | pass | 1.5 |
| `compile_fail/trait_default_field_access` | pass | 1.4 |
| `compile_fail/trait_default_missing_required` | pass | 1.4 |
| `compile_fail/trait_default_override_mismatch` | pass | 1.6 |
| `compile_fail/trait_impl_duplicate` | pass | 1.5 |
| `compile_fail/trait_missing_method` | pass | 1.5 |
| `compile_fail/trait_signature_mismatch` | pass | 1.5 |
| `compile_fail/try_error_mismatch` | pass | 1.5 |
| `compile_fail/type_mismatch` | pass | 1.4 |
| `compile_fail/unbound_generic` | pass | 1.6 |
| `compile_fail/unknown_field` | pass | 1.4 |
| `compile_fail/unknown_method` | pass | 1.5 |
| `compile_fail/unsafe_call_unsafe_fn` | pass | 1.5 |
| `compile_fail/unsafe_deref_outside` | pass | 1.4 |
| `compile_fail/unsafe_offset_outside` | pass | 1.4 |
| `compile_fail/unsafe_volatile_outside` | pass | 1.4 |
| `compile_fail/unsafe_write_through_const` | pass | 1.4 |
| `compile_fail/while_let_binding_scope` | pass | 1.5 |
| `compile_fail/while_let_body_type` | pass | 1.4 |
| `compile_fail/while_let_pattern_mismatch` | pass | 1.4 |
| `compile_fail/wrong_arg_count` | pass | 1.5 |
| `probe_compile_fail/const_cycle` | pass | 1.5 |
| `probe_compile_fail/for_iter_modify_root` | pass | 1.5 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 2.6 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 2.2 |

## 4. Known limitations at this revision (1.1.0)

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
