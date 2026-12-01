/* For collect-aros's relocatable link of soffice.bin (build.sh, with --force-group-allocation):
 * with -ffunction-sections every function with C++ exceptions has its own .gcc_except_table.<name>,
 * and collect-aros's script keeps them apart. Each would be one AROS segment for LoadSeg to
 * allocate and relocate, about 110,000 of them. Merged into one, next to collect-aros's own
 * script (INSERT leaves that script as it is). */
SECTIONS
{
  .gcc_except_table : { *(.gcc_except_table .gcc_except_table.*) }
}
INSERT AFTER .text;
