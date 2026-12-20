/* Fixture-local prototype: the real C strcmp returns int; declaring it as
   C99 bool exercises the Windows FFI Bool result normalization (nonzero low
   32 bits -> true, zero -> false). */
bool strcmp(const char *a, const char *b);
