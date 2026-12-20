Follow these rules strictly for all code generation, refactoring, and edits.

1. Verbose Code Comments

• Explain "What" and "Why": Every comment must explain both what the code is doing and why it is necessary.
• Assume Zero Prior Knowledge: Write all comments for a reader who has no prior knowledge of this codebase, the hardware/devices involved, or external technical papers/datasheets.
• Self-Contained Algorithm Explanations: Explain complex features, hardware interactions, and algorithms in plain, self-contained terms directly in the comments rather than referencing external documentation.
• Granular Function Documentation: Do not just add a header comment to a function. Add inline block comments explaining every distinct logical step or block inside the function body.

2. Constants, Enums, and Data Structures

• No Magic Values: Never use hardcoded "magic" numbers or strings in logic. Extract all literal values into named constants or enums.
• Document Every Constant: Write a complete comment for every constant explaining its purpose, units (if applicable), and why that specific value is used.
• Document Every Enum Value: Write a complete comment for every individual member inside an enum, explaining what state or condition it represents.
• Document Every Struct/Union Member: Write a complete comment for every individual field/member inside a struct or union, explaining its purpose, expected data format, and role in the data structure.