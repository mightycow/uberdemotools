#if defined(__clang__)
#	pragma clang attribute push(__attribute__((no_sanitize("address"))), apply_to = any(function, variable(is_global)))
#	pragma clang attribute push(__attribute__((no_sanitize("undefined"))), apply_to = function)
#endif
