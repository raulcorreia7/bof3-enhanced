data.patch("items",3,{price=1})
data.patch("shops",0,{count=1,category1=0,item1=3})
data.patch("spells",2,{power=80,cost=1})
assert(data.get("items",3).price==1)
assert(data.get("shops",0).item1==3)
assert(data.get("spells",2).cost==1)
data.apply({
    {table="weapons", id=2, fields={price=555}},
    {table="armor", id=1, fields={weight=3}},
    {table="masters", id=0, fields={lesson1=2}},
    {table="genes", id=2, fields={cost=3}},
})
assert(not pcall(data.patch,"items",3,{price=10,unknown=2}))
assert(data.get("items",3).price==1)
