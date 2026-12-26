-- Force the lazy fenv patch that newcclosure/hookfunction install.
local c = newcclosure(function() return 1 end)
print("newcclosure ok", type(c))
print("PATCH_DONE")
