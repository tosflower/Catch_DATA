// 模拟微信图片解码延迟、网络异常和切换视图，不依赖实体相机。
const assert = require('node:assert/strict')
global.Page = p => global.page = p
global.wx = {request:r => global.request = r, setStorageSync(){}}
require('../wechat/pages/car.js')
const p = page
p.setData = patch => Object.assign(p.data,patch)
p.visible = true
p.token = 'test'
p.base = 'http://test'
function frame(n, preview='frame'+n, phase='preview') {
  p.poll()
  request.success({statusCode:200,data:{phase,preview,frame_ms:n,hz:10}})
}
function event(slot) {return {currentTarget:{dataset:{slot}}}}
frame(1)
if (p.frameLoaded) p.frameLoaded(event(0))
const visible = () => p.data.image || p.data['pic'+p.data.front]
const first = visible()
assert.ok(first)
frame(2)
assert.equal(visible(),first,'新帧未解码时必须保留旧帧')
frame(3)
p.frameLoaded(event(1))
assert.match(visible(),/frame2$/)
frame(4)
p.frameFailed(event(0))
assert.match(visible(),/frame2$/)
request.fail({errMsg:'timeout'})
assert.match(visible(),/frame2$/)
frame(5,'')
assert.match(visible(),/frame2$/)
p.toggle()
assert.match(visible(),/frame2$/)
frame(6)
p.frameLoaded(event(0))
assert.match(visible(),/frame6$/)
frame(7,'','idle')
assert.ok(!visible())
console.log('预览切帧测试通过')
// 验证两个在途名额、延迟解码、断流保留以及 HTTP 回退。
let socket
wx.connectSocket=()=>socket={
  sent:0, onOpen(f){this.open=f}, onClose(f){this.closed=f},
  onError(f){this.fail=f}, onMessage(f){this.message=f},
  send(){this.sent++}, close(){}
}
wx.arrayBufferToBase64=buf=>Buffer.from(buf).toString('base64')
frame(8,'')
socket.open()
assert.equal(socket.sent,2)
socket.message({data:new ArrayBuffer(42)})
socket.message({data:new ArrayBuffer(64)})
assert.equal(socket.sent,2)
p.frameLoaded(event(0))
assert.equal(socket.sent,3)
assert.equal(p.pendingFrame.slot,1)
p.frameLoaded(event(1))
p.poll()
assert.match(request.url,/view=meta/)
const last=visible()
socket.fail()
assert.equal(visible(),last)
assert.match(request.url,/view=left/)
p.clearPreview()
console.log('双帧传输和回退测试通过')
