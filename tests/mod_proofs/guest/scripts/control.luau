assert(internals.has("memory"))
after(3,function()
    local address=0x8000f000
    local saved=mem.read_bytes(address,4)
    mem.write_u32(address,0xdeadbeef)
    assert(mem.read_u16(address)==0xbeef)
    assert(mem.read_i16(address+2)==-8531)
    assert(mem.read_u32(address)==0xdeadbeef)
    mem.write_bytes(address,saved)
    assert(mem.read_bytes(address,4)==saved)
    for _,bad in {0,0x28000000,0x38000000,0x8000ffff,0x801fffff,0xffffffff,0/0,math.huge} do
        assert(not pcall(mem.read_u32,bad) and not pcall(mem.write_u32,bad,1))
    end
    mod.log("guest.memory=passed")
    local items=mem.sym("g_Items")
    assert(mem.read_u16(items+3*18+16)==data.get("items",3).price)
    mod.log("guest.symbol=passed")
end)
