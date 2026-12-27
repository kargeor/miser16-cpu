"""Map the ISA names used by the verification harnesses to the selected RTL."""

import re


def core_names(source):
    # Historical v4 has its own module name. It and frozen ISA 1.0 use short register names.
    top = "miser16cpu_v4" if re.search(r"\bmodule\s+miser16cpu_v4\b", source) else "miser16cpu"
    if re.search(r"\breg\s*\[[^]]+\]\s*stack_top\b", source):
        return top, dict(
            T="stack_top", A="address_reg", C="carry", mul_pend="mul_pending", io_pend="io_read_pending"
        )
    return top, {}
