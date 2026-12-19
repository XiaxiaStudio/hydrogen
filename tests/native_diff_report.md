# Hydrogen native backend — frozen-golden regression audit

- Compiler: `Hydrogen (H) 0.5.0-dev` (backend: native (only backend))
- Binary: `build/hydrogen` (sha256 `f7ce8a394bd33854…`)
- Started: 2026-12-20T01:08:54+08:00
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
| `run/alias` | pass | 10.3 |
| `run/alias2` | pass | 11.9 |
| `run/alias3` | pass | 9.0 |
| `run/basic` | pass | 8.9 |
| `run/bool_array` | pass | 9.0 |
| `run/bool_array_edges` | pass | 15.1 |
| `run/bool_array_full` | pass | 14.5 |
| `run/bool_array_oob_read` | pass | 8.6 |
| `run/bool_array_oob_write` | pass | 7.5 |
| `run/bounded_channel_blocking` | pass | 8.8 |
| `run/bounded_channel_capacity_negative` | pass | 7.5 |
| `run/bounded_channel_capacity_zero` | pass | 8.5 |
| `run/bounded_channel_close_recv_panic` | pass | 28.9 |
| `run/bounded_channel_close_send_panic` | pass | 36.7 |
| `run/bounded_channel_closed_try_send_panic` | pass | 8.9 |
| `run/bounded_channel_multi` | pass | 11.3 |
| `run/bounded_channel_recv_closed_panic` | pass | 10.8 |
| `run/bounded_channel_try_send` | pass | 11.8 |
| `run/box_recursive_lists` | pass | 10.8 |
| `run/box_recursive_trees` | pass | 11.0 |
| `run/box_value_semantics` | pass | 11.6 |
| `run/closures_loops` | pass | 11.4 |
| `run/collections` | pass | 16.1 |
| `run/concrete_trait_impl` | pass | 8.7 |
| `run/cond_shortcircuit` | pass | 9.6 |
| `run/cond_shortcircuit_panic` | pass | 9.3 |
| `run/const_lambda` | pass | 10.4 |
| `run/control` | pass | 13.5 |
| `run/dyn_trait_advanced` | pass | 12.2 |
| `run/dyn_trait_basic` | pass | 11.0 |
| `run/dyn_trait_eq_panic` | pass | 9.4 |
| `run/dyn_trait_value_semantics` | pass | 11.9 |
| `run/errors` | pass | 12.0 |
| `run/exit` | pass | 8.1 |
| `run/ffi_demo` | pass | 21.9 |
| `run/filled` | pass | 8.3 |
| `run/flow` | pass | 9.0 |
| `run/functions` | pass | 9.1 |
| `run/game_audio` | pass | 46.8 |
| `run/game_canvas` | pass | 43.3 |
| `run/game_codecs` | pass | 76.3 |
| `run/game_headless` | pass | 48.1 |
| `run/game_input` | pass | 41.5 |
| `run/generic_enum` | pass | 8.9 |
| `run/generic_enum_static` | pass | 8.6 |
| `run/generic_infer` | pass | 10.6 |
| `run/generic_method_generic_fn` | pass | 12.2 |
| `run/generic_methods` | pass | 9.0 |
| `run/generics` | pass | 9.5 |
| `run/generics_more` | pass | 8.9 |
| `run/higher_order_values` | pass | 8.6 |
| `run/if_let` | pass | 11.2 |
| `run/import_main` | pass | 7.4 |
| `run/infer_literals` | pass | 8.4 |
| `run/int_limits` | pass | 8.3 |
| `run/io` | pass | 9.1 |
| `run/iterators_consumers` | pass | 12.1 |
| `run/iterators_core` | pass | 11.1 |
| `run/iterators_for_control` | pass | 13.1 |
| `run/iterators_semantics` | pass | 11.7 |
| `run/json_builtins` | pass | 12.6 |
| `run/large_frame_repro` | pass | 11.5 |
| `run/large_literal_sub` | pass | 9.0 |
| `run/long_slot_ops` | pass | 8.9 |
| `run/main_int` | pass | 12.3 |
| `run/many_params` | pass | 9.9 |
| `run/many_params_methods` | pass | 9.0 |
| `run/many_params_mixed` | pass | 9.7 |
| `run/map_fn` | pass | 8.5 |
| `run/map_panic_lambda` | pass | 7.5 |
| `run/map_struct` | pass | 8.7 |
| `run/match_guard_panic` | pass | 11.9 |
| `run/match_guards` | pass | 9.7 |
| `run/match_neg` | pass | 8.5 |
| `run/match_or_patterns` | pass | 9.5 |
| `run/match_range_patterns` | pass | 11.8 |
| `run/match_struct_patterns` | pass | 13.1 |
| `run/misc` | pass | 9.4 |
| `run/more` | pass | 8.9 |
| `run/oom_filled` | pass | 8.3 |
| `run/panic` | pass | 7.3 |
| `run/print_generic` | pass | 8.6 |
| `run/readme_sample` | pass | 9.0 |
| `run/readme_sample2` | pass | 7.6 |
| `run/reduce_fn` | pass | 8.4 |
| `run/slices` | pass | 8.4 |
| `run/sys_builtins` | pass | 46.7 |
| `run/tcp_repeated_connect` | pass | 9.8 |
| `run/thread_panic` | pass | 8.3 |
| `run/threads` | pass | 13.4 |
| `run/trait_default_methods` | pass | 11.0 |
| `run/traits` | pass | 9.1 |
| `run/traits_generic_more` | pass | 8.9 |
| `run/traits_more` | pass | 8.9 |
| `run/types_order` | pass | 8.8 |
| `run/unbounded_channel_try_send` | pass | 8.2 |
| `run/while_let` | pass | 9.3 |
| `probe/array_copy_call` | pass | 8.7 |
| `probe/array_copy_const` | pass | 8.4 |
| `probe/array_copy_index` | pass | 8.4 |
| `probe/array_copy_push` | pass | 12.2 |
| `probe/array_methods_basic` | pass | 9.7 |
| `probe/array_methods_hof` | pass | 11.8 |
| `probe/array_sort_int` | pass | 12.0 |
| `probe/channel_basic` | pass | 11.9 |
| `probe/channel_bounded` | pass | 8.6 |
| `probe/channel_bounded_capacity_panic` | pass | 7.0 |
| `probe/channel_closed_panic` | pass | 8.6 |
| `probe/clock_epoch` | pass | 48.6 |
| `probe/closure_capture_value` | pass | 8.9 |
| `probe/const_lazy_init` | pass | 8.8 |
| `probe/enum_value_semantics` | pass | 8.9 |
| `probe/eprintln_basic` | pass | 8.8 |
| `probe/eval_order_calls` | pass | 8.1 |
| `probe/float_mod` | pass | 8.9 |
| `probe/float_nan_compare` | pass | 8.8 |
| `probe/float_ops` | pass | 8.9 |
| `probe/float_parse` | pass | 9.2 |
| `probe/float_parse_hex` | pass | 9.3 |
| `probe/float_print` | pass | 12.1 |
| `probe/format_nonliteral` | pass | 6.2 |
| `probe/if_let_panic` | pass | 7.5 |
| `probe/if_let_probe` | pass | 8.2 |
| `probe/int_bounds` | pass | 8.0 |
| `probe/int_float_convert_nan` | pass | 7.0 |
| `probe/int_float_convert_range` | pass | 6.8 |
| `probe/int_float_convert_valid` | pass | 8.1 |
| `probe/int_parse_invalid_msg` | pass | 6.7 |
| `probe/int_parse_overflow` | pass | 7.1 |
| `probe/int_parse_valid` | pass | 8.2 |
| `probe/int_parse_whitespace` | pass | 8.2 |
| `probe/json_shortest_float` | pass | 10.4 |
| `probe/loop_closed_form` | pass | 9.0 |
| `probe/map_value_semantics` | pass | 8.8 |
| `probe/match_exhaustive` | pass | 7.9 |
| `probe/math_functions` | pass | 9.1 |
| `probe/nested_value_semantics` | pass | 10.0 |
| `probe/option_result_flow` | pass | 8.1 |
| `probe/print_eval_order` | pass | 8.5 |
| `probe/runtime_io_edges` | pass | 22.4 |
| `probe/string_core` | pass | 8.3 |
| `probe/string_iteration` | pass | 7.5 |
| `probe/string_methods` | pass | 8.0 |
| `probe/struct_value_semantics` | pass | 12.1 |
| `probe/thread_panic_join` | pass | 8.3 |
| `probe/threads_shared` | pass | 15.5 |
| `probe/trait_default_dispatch` | pass | 8.8 |
| `probe/while_let_probe` | pass | 9.2 |
| `native/args` | pass | 8.5 |
| `native/arith` | pass | 8.3 |
| `native/arrays` | pass | 8.5 |
| `native/consts` | pass | 8.1 |
| `native/control` | pass | 8.4 |
| `native/exit_builtin` | pass | 6.8 |
| `native/exit_code` | pass | 7.7 |
| `native/floats` | pass | 8.1 |
| `native/funcs` | pass | 8.2 |
| `native/panic_assert` | pass | 8.1 |
| `native/panic_div` | pass | 7.1 |
| `native/panic_mod` | pass | 6.9 |
| `native/panic_oob` | pass | 7.1 |
| `native/panic_shift` | pass | 7.9 |
| `native/strings` | pass | 8.6 |
| `compile_fail/ambiguous_trait_method` | pass | 4.0 |
| `compile_fail/bool_nonexhaustive` | pass | 3.8 |
| `compile_fail/box_bad_method` | pass | 3.9 |
| `compile_fail/box_const_set` | pass | 3.9 |
| `compile_fail/box_get_mismatch` | pass | 3.8 |
| `compile_fail/box_infer_payload` | pass | 3.8 |
| `compile_fail/box_new_wrong_payload` | pass | 4.3 |
| `compile_fail/box_set_immutable` | pass | 4.0 |
| `compile_fail/box_set_mismatch` | pass | 3.8 |
| `compile_fail/break_outside_loop` | pass | 3.8 |
| `compile_fail/captured_mutation` | pass | 4.4 |
| `compile_fail/duplicate_function` | pass | 3.9 |
| `compile_fail/duplicate_method` | pass | 3.9 |
| `compile_fail/duplicate_type` | pass | 3.8 |
| `compile_fail/dyn_coerce_not_impl` | pass | 3.9 |
| `compile_fail/dyn_generic_method` | pass | 3.7 |
| `compile_fail/dyn_inherent_method` | pass | 4.2 |
| `compile_fail/dyn_non_trait` | pass | 4.0 |
| `compile_fail/dyn_order` | pass | 4.4 |
| `compile_fail/dyn_receiver_mutation` | pass | 3.9 |
| `compile_fail/dyn_self_param` | pass | 3.9 |
| `compile_fail/dyn_self_return` | pass | 4.4 |
| `compile_fail/dyn_static_call` | pass | 4.1 |
| `compile_fail/dyn_static_decl` | pass | 3.5 |
| `compile_fail/dyn_trait_as_type` | pass | 3.7 |
| `compile_fail/dyn_unknown_trait` | pass | 4.0 |
| `compile_fail/expr_depth_too_deep` | pass | 16.9 |
| `compile_fail/for_over_map` | pass | 3.7 |
| `compile_fail/format_too_few` | pass | 3.9 |
| `compile_fail/format_too_many` | pass | 3.9 |
| `compile_fail/format_unmatched_brace` | pass | 3.9 |
| `compile_fail/function_field_equality` | pass | 4.0 |
| `compile_fail/function_value_mismatch` | pass | 3.7 |
| `compile_fail/generic_impl_bound` | pass | 4.3 |
| `compile_fail/generic_method_bound_not_satisfied` | pass | 4.2 |
| `compile_fail/generic_method_unbound` | pass | 3.7 |
| `compile_fail/if_let_binding_scope` | pass | 3.7 |
| `compile_fail/if_let_else_binding_scope` | pass | 4.2 |
| `compile_fail/if_let_never_scrutinee` | pass | 3.8 |
| `compile_fail/if_let_no_else_value` | pass | 3.5 |
| `compile_fail/if_let_or_pattern_binding` | pass | 3.9 |
| `compile_fail/if_let_pattern_mismatch` | pass | 3.9 |
| `compile_fail/if_let_scrutinee_mismatch` | pass | 3.8 |
| `compile_fail/if_let_type_mismatch` | pass | 4.0 |
| `compile_fail/if_without_else_value` | pass | 4.0 |
| `compile_fail/immutable_assignment` | pass | 4.1 |
| `compile_fail/iterator_chain_mismatch` | pass | 3.9 |
| `compile_fail/iterator_collect_wrong_type` | pass | 3.9 |
| `compile_fail/iterator_filter_non_bool` | pass | 4.1 |
| `compile_fail/iterator_for_non_iterable` | pass | 4.3 |
| `compile_fail/iterator_map_wrong_type` | pass | 4.0 |
| `compile_fail/iterator_next_immutable` | pass | 4.1 |
| `compile_fail/iterator_next_temporary` | pass | 3.8 |
| `compile_fail/iterator_type_arity` | pass | 7.7 |
| `compile_fail/iterator_unknown_method` | pass | 7.4 |
| `compile_fail/iterator_zip_non_iterator` | pass | 17.4 |
| `compile_fail/lambda_return_mismatch` | pass | 33.7 |
| `compile_fail/map_bad_key` | pass | 22.2 |
| `compile_fail/match_after_catchall` | pass | 4.0 |
| `compile_fail/match_guard_after_catchall` | pass | 5.9 |
| `compile_fail/match_guard_nonexhaustive` | pass | 8.2 |
| `compile_fail/match_guard_partial` | pass | 7.5 |
| `compile_fail/match_guard_type` | pass | 4.2 |
| `compile_fail/match_or_nested_binding` | pass | 7.7 |
| `compile_fail/match_or_pattern_bindings` | pass | 4.0 |
| `compile_fail/match_range_empty` | pass | 4.1 |
| `compile_fail/match_range_guard_nonexhaustive` | pass | 4.1 |
| `compile_fail/match_range_non_int` | pass | 4.1 |
| `compile_fail/match_range_non_int_scrutinee` | pass | 7.4 |
| `compile_fail/match_range_non_literal` | pass | 3.8 |
| `compile_fail/match_range_nonexhaustive` | pass | 3.7 |
| `compile_fail/match_range_or_binding` | pass | 3.7 |
| `compile_fail/match_range_reversed` | pass | 3.8 |
| `compile_fail/match_struct_after_catchall` | pass | 4.8 |
| `compile_fail/match_struct_binding_immutable` | pass | 4.0 |
| `compile_fail/match_struct_binding_scope` | pass | 7.7 |
| `compile_fail/match_struct_duplicate_field` | pass | 4.2 |
| `compile_fail/match_struct_missing_field` | pass | 4.2 |
| `compile_fail/match_struct_nested_nonexhaustive` | pass | 3.7 |
| `compile_fail/match_struct_non_struct` | pass | 3.8 |
| `compile_fail/match_struct_nonexhaustive` | pass | 4.2 |
| `compile_fail/match_struct_or_binding` | pass | 4.4 |
| `compile_fail/match_struct_or_binding_shorthand` | pass | 7.4 |
| `compile_fail/match_struct_unknown_field` | pass | 3.1 |
| `compile_fail/match_struct_wrong_type` | pass | 3.9 |
| `compile_fail/missing_return` | pass | 4.2 |
| `compile_fail/missing_trait_bound` | pass | 3.8 |
| `compile_fail/mutate_during_iteration` | pass | 3.6 |
| `compile_fail/nested_nonexhaustive` | pass | 3.6 |
| `compile_fail/none_unbound` | pass | 3.8 |
| `compile_fail/nonexhaustive_match` | pass | 3.9 |
| `compile_fail/print_function` | pass | 3.9 |
| `compile_fail/range_outside_for` | pass | 3.9 |
| `compile_fail/recursive_alias` | pass | 5.6 |
| `compile_fail/recursive_alias_struct` | pass | 4.1 |
| `compile_fail/recursive_enum_payload` | pass | 4.0 |
| `compile_fail/recursive_struct` | pass | 4.5 |
| `compile_fail/recursive_struct_array` | pass | 7.1 |
| `compile_fail/reserved_alias_name` | pass | 8.0 |
| `compile_fail/reserved_struct_name` | pass | 3.8 |
| `compile_fail/reserved_type_param` | pass | 3.9 |
| `compile_fail/return_in_const` | pass | 3.5 |
| `compile_fail/static_method_bound_not_satisfied` | pass | 3.6 |
| `compile_fail/static_via_instance` | pass | 4.9 |
| `compile_fail/trait_bound_not_satisfied` | pass | 3.8 |
| `compile_fail/trait_default_field_access` | pass | 4.1 |
| `compile_fail/trait_default_missing_required` | pass | 8.0 |
| `compile_fail/trait_default_override_mismatch` | pass | 4.0 |
| `compile_fail/trait_impl_duplicate` | pass | 4.3 |
| `compile_fail/trait_missing_method` | pass | 7.3 |
| `compile_fail/trait_signature_mismatch` | pass | 4.1 |
| `compile_fail/try_error_mismatch` | pass | 7.4 |
| `compile_fail/type_mismatch` | pass | 3.6 |
| `compile_fail/unbound_generic` | pass | 3.5 |
| `compile_fail/unknown_field` | pass | 3.6 |
| `compile_fail/unknown_method` | pass | 3.9 |
| `compile_fail/while_let_binding_scope` | pass | 3.7 |
| `compile_fail/while_let_body_type` | pass | 3.9 |
| `compile_fail/while_let_pattern_mismatch` | pass | 3.8 |
| `compile_fail/wrong_arg_count` | pass | 4.0 |
| `probe_compile_fail/const_cycle` | pass | 3.7 |
| `probe_compile_fail/for_iter_modify_root` | pass | 6.2 |
| `probe_compile_fail/match_non_exhaustive_enum` | pass | 3.7 |
| `probe_compile_fail/match_non_exhaustive_int` | pass | 4.2 |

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
