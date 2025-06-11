# Public & Private

For now I'm keeping everything public, this makes a lot of sense for transient types and data transform types, but I have cases where OOP is more suitable, there state management makes it easy to mess something up just by acessing field directly.

Generally, you don't want to expose what you don't want to be accessible on an interface level, it's always easier to have features opt-in instead of opt-out where they already spread along the entire codebase.

The simplest example is having a `Count` in a data structure, if you keep it a variable you will suddenly need to keep track of `Count` everywhere to update it accordingly, and you don't want it to be modifiable.