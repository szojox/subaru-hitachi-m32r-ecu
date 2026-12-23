// Builds FakeJ2534.dll with native exports that call FakeCore.
.assembly extern mscorlib { .publickeytoken = (B7 7A 5C 56 19 34 E0 89) .ver 4:0:0:0 }
.assembly extern FakeCore {}
.assembly FakeJ2534 {}
.module FakeJ2534.dll
.corflags 0x00000002
.vtfixup [1] int32 fromunmanaged at VT_0
.data VT_0 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_1
.data VT_1 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_2
.data VT_2 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_3
.data VT_3 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_4
.data VT_4 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_5
.data VT_5 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_6
.data VT_6 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_7
.data VT_7 = int32(0)
.vtfixup [1] int32 fromunmanaged at VT_8
.data VT_8 = int32(0)
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruOpen(native int, native int) cil managed
{
  .vtentry 1 : 1
  .export [1] as PassThruOpen
  .maxstack 8
  ldarg 0
  ldarg 1
  call int32 [FakeCore]FakeCore::Open(native int, native int)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruClose(int32) cil managed
{
  .vtentry 2 : 1
  .export [2] as PassThruClose
  .maxstack 8
  ldarg 0
  call int32 [FakeCore]FakeCore::Close(int32)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruConnect(int32, int32, int32, int32, native int) cil managed
{
  .vtentry 3 : 1
  .export [3] as PassThruConnect
  .maxstack 8
  ldarg 0
  ldarg 1
  ldarg 2
  ldarg 3
  ldarg 4
  call int32 [FakeCore]FakeCore::Connect(int32, int32, int32, int32, native int)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruDisconnect(int32) cil managed
{
  .vtentry 4 : 1
  .export [4] as PassThruDisconnect
  .maxstack 8
  ldarg 0
  call int32 [FakeCore]FakeCore::Disconnect(int32)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruReadMsgs(int32, native int, native int, int32) cil managed
{
  .vtentry 5 : 1
  .export [5] as PassThruReadMsgs
  .maxstack 8
  ldarg 0
  ldarg 1
  ldarg 2
  ldarg 3
  call int32 [FakeCore]FakeCore::Read(int32, native int, native int, int32)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruWriteMsgs(int32, native int, native int, int32) cil managed
{
  .vtentry 6 : 1
  .export [6] as PassThruWriteMsgs
  .maxstack 8
  ldarg 0
  ldarg 1
  ldarg 2
  ldarg 3
  call int32 [FakeCore]FakeCore::Write(int32, native int, native int, int32)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruStartMsgFilter(int32, int32, native int, native int, native int, native int) cil managed
{
  .vtentry 7 : 1
  .export [7] as PassThruStartMsgFilter
  .maxstack 8
  ldarg 0
  ldarg 1
  ldarg 2
  ldarg 3
  ldarg 4
  ldarg 5
  call int32 [FakeCore]FakeCore::Filter(int32, int32, native int, native int, native int, native int)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruIoctl(int32, int32, native int, native int) cil managed
{
  .vtentry 8 : 1
  .export [8] as PassThruIoctl
  .maxstack 8
  ldarg 0
  ldarg 1
  ldarg 2
  ldarg 3
  call int32 [FakeCore]FakeCore::Ioctl(int32, int32, native int, native int)
  ret
}
.method public static int32 modopt([mscorlib]System.Runtime.CompilerServices.CallConvStdcall) PassThruGetLastError(native int) cil managed
{
  .vtentry 9 : 1
  .export [9] as PassThruGetLastError
  .maxstack 8
  ldarg 0
  call int32 [FakeCore]FakeCore::LastError(native int)
  ret
}
