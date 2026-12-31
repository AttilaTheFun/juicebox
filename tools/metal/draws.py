# draws.py: does the GPU draw? One texture is cleared to a colour and read back, through everything a program's drawing goes through (Metal,
# iokitd, mtlvk). Exits with 0 when every pixel has the colour, else says what is missing. In macOS, with any python3; nothing to compile.
import ctypes, sys
from ctypes import c_bool, c_char_p, c_double, c_uint64, c_void_p
objc = ctypes.CDLL("/usr/lib/libobjc.A.dylib")
metal = ctypes.CDLL("/System/Library/Frameworks/Metal.framework/Metal")
objc.objc_getClass.restype = objc.sel_registerName.restype = metal.MTLCreateSystemDefaultDevice.restype = c_void_p
objc.objc_getClass.argtypes = objc.sel_registerName.argtypes = [c_char_p]
class Color(ctypes.Structure): _fields_ = [(n, c_double) for n in "rgba"]
class Three(ctypes.Structure): _fields_ = [(n, c_uint64) for n in "xyz"]
def send(target, name, *arguments, types=(), result=c_void_p):
    if not target: sys.exit("draws.py: nothing to ask for %s" % name)
    call = ctypes.CFUNCTYPE(result, c_void_p, c_void_p, *types)(ctypes.cast(objc.objc_msgSend, c_void_p).value)
    return call(target, objc.sel_registerName(name.encode()), *arguments)
u, p = c_uint64, c_void_p
W, H, BGRA, SHARED, PRIVATE = 64, 32, 80, 0, 2
device = metal.MTLCreateSystemDefaultDevice()
if not device: sys.exit("draws.py: no Metal device")
queue = send(device, "newCommandQueue")
description = send(objc.objc_getClass(b"MTLTextureDescriptor"), "texture2DDescriptorWithPixelFormat:width:height:mipmapped:", BGRA, W, H, False, types=(u, u, u, c_bool))
send(description, "setUsage:", 4, types=(u,), result=None)             # (a render target)
send(description, "setStorageMode:", PRIVATE, types=(u,), result=None)
texture = send(device, "newTextureWithDescriptor:", description, types=(p,))
buffer = send(device, "newBufferWithLength:options:", W * H * 4, SHARED, types=(u, u))
render = send(objc.objc_getClass(b"MTLRenderPassDescriptor"), "renderPassDescriptor")
target = send(send(render, "colorAttachments"), "objectAtIndexedSubscript:", 0, types=(u,))
send(target, "setTexture:", texture, types=(p,), result=None)
send(target, "setLoadAction:", 2, types=(u,), result=None)             # (clear)
send(target, "setStoreAction:", 1, types=(u,), result=None)            # (store)
send(target, "setClearColor:", Color(1, 0.4, 0.2, 1), types=(Color,), result=None)
commands = send(queue, "commandBuffer")
send(send(commands, "renderCommandEncoderWithDescriptor:", render, types=(p,)), "endEncoding", result=None)
copy = send(commands, "blitCommandEncoder")
send(copy, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:",
    texture, 0, 0, Three(0, 0, 0), Three(W, H, 1), buffer, 0, W * 4, W * H * 4, types=(p, u, u, Three, Three, p, u, u, u), result=None)
send(copy, "endEncoding", result=None)
send(commands, "commit", result=None)
send(commands, "waitUntilCompleted", result=None)
status = send(commands, "status", result=u)
pixels = ctypes.string_at(send(buffer, "contents"), W * H * 4)
if status != 4 or pixels != bytes((51, 102, 255, 255)) * (W * H):
    sys.exit("draws.py: the GPU didn't draw: the commands' status is %d (4 is done), and the first pixel is %s" % (status, tuple(pixels[:4])))
print("draws.py: ok")
