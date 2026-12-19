# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `f7ce8a394bd33854…`)
- Started: 2026-12-20T01:12:21+08:00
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

**287/287 passed, 0 failed**

| group | total | pass | fail |
|---|---:|---:|---:|
| tests/run (run golden) (`run/`) | 97 | 97 | 0 |
| tests/native_probes (semantic probes) (`probe/`) | 51 | 51 | 0 |
| tests/native (native backend tests) (`native/`) | 15 | 15 | 0 |
| tests/compile_fail (diagnostics) (`compile_fail/`) | 120 | 120 | 0 |
| tests/native_probes/compile_fail (diagnostics) (`probe_compile_fail/`) | 4 | 4 | 0 |
| **Total** | **287** | **287** | **0** |

## 3. Per-case results

| case | status | elapsed (ms) |
|---|---|---:|
| `run/alias` | pass | 17.9 |
| `run/alias2` | pass | 17.3 |
| `run/alias3` | pass | 17.9 |
| `run/basic` | pass | 17.8 |
| `run/bool_array` | pass | 20.1 |
| `run/bool_array_edges` | pass | 30.2 |
| `run/bool_array_full` | pass | 28.6 |
| `run/bool_array_oob_read` | pass | 15.9 |
| `run/bool_array_oob_write` | pass | 15.9 |
| `run/bounded_channel_blocking` | pass | 15.8 |
| `run/bounded_channel_capacity_negative` | pass | 17.5 |
| `run/bounded_channel_capacity_zero` | pass | 11.6 |
| `run/bounded_channel_close_recv_panic` | pass | 44.4 |
| `run/bounded_channel_close_send_panic` | pass | 34.3 |
| `run/bounded_channel_closed_try_send_panic` | pass | 17.7 |
| `run/bounded_channel_multi` | pass | 30.4 |
| `run/bounded_channel_recv_closed_panic` | pass | 16.9 |
| `run/bounded_channel_try_send` | pass | 15.0 |
| `run/box_recursive_lists` | pass | 23.8 |
| `run/box_recursive_trees` | pass | 16.7 |
| `run/box_value_semantics` | pass | 26.3 |
| `run/closures_loops` | pass | 16.0 |
| `run/collections` | pass | 17.0 |
| `run/concrete_trait_impl` | pass | 15.4 |
| `run/cond_shortcircuit` | pass | 16.7 |
| `run/cond_shortcircuit_panic` | pass | 16.0 |
| `run/const_lambda` | pass | 19.6 |
| `run/control` | pass | 20.2 |
| `run/dyn_trait_advanced` | pass | 31.2 |
| `run/dyn_trait_basic` | pass | 18.6 |
| `run/dyn_trait_eq_panic` | pass | 17.8 |
| `run/dyn_trait_value_semantics` | pass | 23.9 |
| `run/errors` | pass | 23.8 |
| `run/exit` | pass | 16.3 |
| `run/ffi_demo` | pass | 48.0 |
| `run/filled` | pass | 15.8 |
| `run/flow` | pass | 15.6 |
| `run/functions` | pass | 16.3 |
| `run/game_audio` | pass | 92.1 |
| `run/game_canvas` | pass | 99.8 |
| `run/game_codecs` | pass | 91.1 |
| `run/game_headless` | pass | 48.0 |
| `run/game_input` | pass | 45.9 |
| `run/generic_enum` | pass | 10.4 |
| `run/generic_enum_static` | pass | 12.0 |
| `run/generic_infer` | pass | 16.0 |
| `run/generic_method_generic_fn` | pass | 20.2 |
| `run/generic_methods` | pass | 16.0 |
| `run/generics` | pass | 15.3 |
| `run/generics_more` | pass | 18.3 |
| `run/higher_order_values` | pass | 12.8 |
| `run/if_let` | pass | 33.7 |
| `run/import_main` | pass | 15.0 |
| `run/infer_literals` | pass | 15.4 |
| `run/int_limits` | pass | 17.4 |
| `run/io` | pass | 15.0 |
| `run/iterators_consumers` | pass | 29.0 |
| `run/iterators_core` | pass | 27.6 |
| `run/iterators_for_control` | pass | 16.2 |
| `run/iterators_semantics` | pass | 23.9 |
| `run/json_builtins` | pass | 17.0 |
| `run/large_frame_repro` | pass | 19.1 |
| `run/large_literal_sub` | pass | 19.6 |
| `run/long_slot_ops` | pass | 16.1 |
| `run/main_int` | pass | 16.0 |
| `run/many_params` | pass | 16.7 |
| `run/many_params_methods` | pass | 19.3 |
| `run/many_params_mixed` | pass | 15.7 |
| `run/map_fn` | pass | 14.7 |
| `run/map_panic_lambda` | pass | 17.5 |
| `run/map_struct` | pass | 16.1 |
| `run/match_guard_panic` | pass | 19.3 |
| `run/match_guards` | pass | 20.4 |
| `run/match_neg` | pass | 19.5 |
| `run/match_or_patterns` | pass | 20.2 |
| `run/match_range_patterns` | pass | 17.4 |
| `run/match_struct_patterns` | pass | 26.5 |
| `run/misc` | pass | 17.7 |
| `run/more` | pass | 14.3 |
| `run/oom_filled` | pass | 16.2 |
| `run/panic` | pass | 15.6 |
| `run/print_generic` | pass | 15.1 |
| `run/readme_sample` | pass | 16.3 |
| `run/readme_sample2` | pass | 20.3 |
| `run/reduce_fn` | pass | 15.7 |
| `run/slices` | pass | 15.7 |
| `run/sys_builtins` | pass | 57.6 |
| `run/tcp_repeated_connect` | pass | 19.1 |
| `run/thread_panic` | pass | 23.8 |
| `run/threads` | pass | 23.1 |
| `run/trait_default_methods` | pass | 23.4 |
| `run/traits` | pass | 18.0 |
| `run/traits_generic_more` | pass | 19.3 |
| `run/traits_more` | pass | 20.3 |
| `run/types_order` | pass | 17.5 |
| `run/unbounded_channel_try_send` | pass | 15.6 |
| `run/while_let` | pass | 22.9 |
| `probe/array_copy_call` | pass | 15.8 |
| `probe/array_copy_const` | pass | 24.2 |
| `probe/array_copy_index` | pass | 25.0 |
| `probe/array_copy_push` | pass | 24.1 |
| `probe/array_methods_basic` | pass | 23.9 |
| `probe/array_methods_hof` | pass | 22.7 |
| `probe/array_sort_int` | pass | 25.7 |
| `probe/channel_basic` | pass | 22.3 |
| `probe/channel_bounded` | pass | 23.7 |
| `probe/channel_bounded_capacity_panic` | pass | 18.5 |
| `probe/channel_closed_panic` | pass | 21.8 |
| `probe/clock_epoch` | pass | 65.5 |
| `probe/closure_capture_value` | pass | 18.4 |
| `probe/const_lazy_init` | pass | 14.0 |
| `probe/enum_value_semantics` | pass | 16.2 |
| `probe/eprintln_basic` | pass | 33.7 |
| `probe/eval_order_calls` | pass | 18.5 |
| `probe/float_mod` | pass | 18.6 |
| `probe/float_nan_compare` | pass | 15.8 |
| `probe/float_ops` | pass | 18.6 |
| `probe/float_parse` | pass | 16.9 |
| `probe/float_parse_hex` | pass | 26.9 |
| `probe/float_print` | pass | 15.1 |
| `probe/format_nonliteral` | pass | 24.6 |
| `probe/if_let_panic` | pass | 17.5 |
| `probe/if_let_probe` | pass | 18.7 |
| `probe/int_bounds` | pass | 20.1 |
| `probe/int_float_convert_nan` | pass | 16.0 |
| `probe/int_float_convert_range` | pass | 20.1 |
| `probe/int_float_convert_valid` | pass | 19.7 |
| `probe/int_parse_invalid_msg` | pass | 20.0 |
| `probe/int_parse_overflow` | pass | 15.9 |
| `probe/int_parse_valid` | pass | 16.0 |
| `probe/int_parse_whitespace` | pass | 19.7 |
| `probe/json_shortest_float` | pass | 25.8 |
| `probe/loop_closed_form` | pass | 22.3 |
| `probe/map_value_semantics` | pass | 15.6 |
| `probe/match_exhaustive` | pass | 17.1 |
| `probe/math_functions` | pass | 23.4 |
| `probe/nested_value_semantics` | pass | 16.0 |
| `probe/option_result_flow` | pass | 16.4 |
| `probe/print_eval_order` | pass | 13.2 |
| `probe/runtime_io_edges` | pass | 38.3 |
| `probe/string_core` | pass | 19.2 |
| `probe/string_iteration` | pass | 16.5 |
| `probe/string_methods` | pass | 20.3 |
| `probe/struct_value_semantics` | pass | 12.8 |
| `probe/thread_panic_join` | pass | 9.9 |
| `probe/threads_shared` | pass | 32.9 |
| `probe/trait_default_dispatch` | pass | 16.0 |
| `probe/while_let_probe` | pass | 23.9 |
| `native/args` | pass | 16.1 |
| `native/arith` | pass | 19.5 |
| `native/arrays` | pass | 17.2 |
| `native/consts` | pass | 19.2 |
| `native/control` | pass | 17.5 |
| `native/exit_builtin` | pass | 9.8 |
| `native/exit_code` | pass | 12.2 |
| `native/floats` | pass | 16.1 |
| `native/funcs` | pass | 15.5 |
| `native/panic_assert` | pass | 16.4 |
| `native/panic_div` | pass | 17.0 |
| `native/panic_mod` | pass | 19.0 |
| `native/panic_oob` | pass | 19.2 |
| `native/panic_shift` | pass | 24.2 |
| `native/strings` | pass | 17.2 |
| `compile_fail/ambiguous_trait_method` | pass | 14.3 |
| `compile_fail/bool_nonexhaustive` | pass | 7.7 |
| `compile_fail/box_bad_method` | pass | 10.3 |
| `compile_fail/box_const_set` | pass | 7.3 |
| `compile_fail/box_get_mismatch` | pass | 14.6 |
| `compile_fail/box_infer_payload` | pass | 7.0 |
| `compile_fail/box_new_wrong_payload` | pass | 7.8 |
| `compile_fail/box_set_immutable` | pass | 8.0 |
| `compile_fail/box_set_mismatch` | pass | 9.8 |
| `compile_fail/break_outside_loop` | pass | 5.9 |
| `compile_fail/captured_mutation` | pass | 9.1 |
| `compile_fail/duplicate_function` | pass | 7.4 |
| `compile_fail/duplicate_method` | pass | 9.6 |
| `compile_fail/duplicate_type` | pass | 5.9 |
| `compile_fail/dyn_coerce_not_impl` | pass | 9.4 |
| `compile_fail/dyn_generic_method` | pass | 8.3 |
| `compile_fail/dyn_inherent_method` | pass | 6.6 |
| `compile_fail/dyn_non_trait` | pass | 9.9 |
| `compile_fail/dyn_order` | pass | 5.8 |
| `compile_fail/dyn_receiver_mutation` | pass | 11.5 |
| `compile_fail/dyn_self_param` | pass | 7.9 |
| `compile_fail/dyn_self_return` | pass | 5.2 |
| `compile_fail/dyn_static_call` | pass | 12.3 |
| `compile_fail/dyn_static_decl` | pass | 7.2 |
| `compile_fail/dyn_trait_as_type` | pass | 7.7 |
| `compile_fail/dyn_unknown_trait` | pass | 7.9 |
| `compile_fail/expr_depth_too_deep` | pass | 35.0 |
| `compile_fail/for_over_map` | pass | 12.6 |
| `compile_fail/format_too_few` | pass | 7.6 |
| `compile_fail/format_too_many` | pass | 8.2 |
| `compile_fail/format_unmatched_brace` | pass | 7.4 |
| `compile_fail/function_field_equality` | pass | 8.1 |
| `compile_fail/function_value_mismatch` | pass | 8.1 |
| `compile_fail/generic_impl_bound` | pass | 8.0 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 6.4 |
| `compile_fail/generic_method_unbound` | pass | 6.1 |
| `compile_fail/if_let_binding_scope` | pass | 7.1 |
| `compile_fail/if_let_else_binding_scope` | pass | 8.2 |
| `compile_fail/if_let_never_scrutinee` | pass | 5.7 |
| `compile_fail/if_let_no_else_value` | pass | 10.1 |
| `compile_fail/if_let_or_pattern_binding` | pass | 14.0 |
| `compile_fail/if_let_pattern_mismatch` | pass | 10.6 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 11.9 |
| `compile_fail/if_let_type_mismatch` | pass | 7.7 |
| `compile_fail/if_without_else_value` | pass | 7.9 |
| `compile_fail/immutable_assignment` | pass | 8.0 |
| `compile_fail/iterator_chain_mismatch` | pass | 7.8 |
| `compile_fail/iterator_collect_wrong_type` | pass | 8.0 |
| `compile_fail/iterator_filter_non_bool` | pass | 6.3 |
| `compile_fail/iterator_for_non_iterable` | pass | 5.9 |
| `compile_fail/iterator_map_wrong_type` | pass | 7.6 |
| `compile_fail/iterator_next_immutable` | pass | 7.6 |
| `compile_fail/iterator_next_temporary` | pass | 12.2 |
| `compile_fail/iterator_type_arity` | pass | 6.5 |
| `compile_fail/iterator_unknown_method` | pass | 6.1 |
| `compile_fail/iterator_zip_non_iterator` | pass | 6.9 |
| `compile_fail/lambda_return_mismatch` | pass | 4.6 |
| `compile_fail/map_bad_key` | pass | 6.8 |
| `compile_fail/match_after_catchall` | pass | 8.4 |
| `compile_fail/match_guard_after_catchall` | pass | 13.0 |
| `compile_fail/match_guard_nonexhaustive` | pass | 7.0 |
| `compile_fail/match_guard_partial` | pass | 4.7 |
| `compile_fail/match_guard_type` | pass | 6.2 |
| `compile_fail/match_or_nested_binding` | pass | 8.7 |
| `compile_fail/match_or_pattern_bindings` | pass | 5.5 |
| `compile_fail/match_range_empty` | pass | 9.8 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 6.4 |
| `compile_fail/match_range_non_int` | pass | 7.6 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 9.3 |
| `compile_fail/match_range_non_literal` | pass | 8.3 |
| `compile_fail/match_range_nonexhaustive` | pass | 6.5 |
| `compile_fail/match_range_or_binding` | pass | 7.6 |
| `compile_fail/match_range_reversed` | pass | 8.3 |
| `compile_fail/match_struct_after_catchall` | pass | 6.9 |
| `compile_fail/match_struct_binding_immutable` | pass | 8.2 |
| `compile_fail/match_struct_binding_scope` | pass | 6.4 |
| `compile_fail/match_struct_duplicate_field` | pass | 6.8 |
| `compile_fail/match_struct_missing_field` | pass | 11.1 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 8.5 |
| `compile_fail/match_struct_non_struct` | pass | 10.8 |
| `compile_fail/match_struct_nonexhaustive` | pass | 8.1 |
| `compile_fail/match_struct_or_binding` | pass | 7.8 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 7.2 |
| `compile_fail/match_struct_unknown_field` | pass | 7.2 |
| `compile_fail/match_struct_wrong_type` | pass | 6.7 |
| `compile_fail/missing_return` | pass | 7.4 |
| `compile_fail/missing_trait_bound` | pass | 9.0 |
| `compile_fail/mutate_during_iteration` | pass | 6.8 |
| `compile_fail/nested_nonexhaustive` | pass | 7.9 |
| `compile_fail/none_unbound` | pass | 10.0 |
| `compile_fail/nonexhaustive_match` | pass | 7.3 |
| `compile_fail/print_function` | pass | 6.8 |
| `compile_fail/range_outside_for` | pass | 8.1 |
| `compile_fail/recursive_alias` | pass | 7.1 |
| `compile_fail/recursive_alias_struct` | pass | 7.9 |
| `compile_fail/recursive_enum_payload` | pass | 14.0 |
| `compile_fail/recursive_struct` | pass | 6.6 |
| `compile_fail/recursive_struct_array` | pass | 9.9 |
| `compile_fail/reserved_alias_name` | pass | 6.3 |
| `compile_fail/reserved_struct_name` | pass | 8.8 |
| `compile_fail/reserved_type_param` | pass | 7.5 |
| `compile_fail/return_in_const` | pass | 9.4 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 5.9 |
| `compile_fail/static_via_instance` | pass | 8.2 |
| `compile_fail/trait_bound_not_satisfied` | pass | 7.6 |
| `compile_fail/trait_default_field_access` | pass | 8.0 |
| `compile_fail/trait_default_missing_required` | pass | 10.1 |
| `compile_fail/trait_default_override_mismatch` | pass | 6.2 |
| `compile_fail/trait_impl_duplicate` | pass | 7.9 |
| `compile_fail/trait_missing_method` | pass | 9.0 |
| `compile_fail/trait_signature_mismatch` | pass | 6.5 |
| `compile_fail/try_error_mismatch` | pass | 8.3 |
| `compile_fail/type_mismatch` | pass | 5.7 |
| `compile_fail/unbound_generic` | pass | 6.8 |
| `compile_fail/unknown_field` | pass | 6.6 |
| `compile_fail/unknown_method` | pass | 8.3 |
| `compile_fail/while_let_binding_scope` | pass | 14.2 |
| `compile_fail/while_let_body_type` | pass | 14.3 |
| `compile_fail/while_let_pattern_mismatch` | pass | 4.9 |
| `compile_fail/wrong_arg_count` | pass | 5.7 |
| `probe_compile_fail/const_cycle` | pass | 4.2 |
| `probe_compile_fail/for_iter_modify_root` | pass | 4.1 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 4.7 |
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
