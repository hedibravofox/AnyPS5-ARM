# TechnicalDebt

## add Functional

- The [translator](../../tools/translator/src/Lifter.cpp) follows a jump-table target saved on the stack by the slot's register and offset. If `rsp` changes between the save and the jump, or the table's address or index is what was saved, it finds no targets. `--discover` and `--census` name every table that leads back into its function without a matching jump; it checks 4-byte tables in read-only data only. No table of Minecraft, GTA V or Hollow Knight is left. Closes when: the translator tracks stack slots by their distance from the function's entry `rsp`, for all three values.
