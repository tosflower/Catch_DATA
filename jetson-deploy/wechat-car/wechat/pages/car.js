const phases = {idle:'待机', opening:'正在连接设备', preview:'预览中', starting:'正在启动', recording:'采集中', stopping:'正在保存', closing:'正在关闭', error:'设备异常'}
const validIP = ip => ip.split('.').length === 4 && ip.split('.').every(n => /^(0|[1-9]\d{0,2})$/.test(n) && +n < 256)
const fmt = (v, n) => Number.isFinite(v) ? v.toFixed(n) : '—'

Page({
  data: {menuOpen:false,touchMode:false,padReady:false,sticks:['move','turn'],padKeys:[{bit:64,name:'LB 左'},{bit:16,name:'Y 回正'},{bit:128,name:'RB 右'},{bit:256,name:'LT −'},{bit:1,name:'A 采集'},{bit:512,name:'RT +'},{bit:8192,name:'L3 抱闸'},{bit:1024,name:'Select'},{bit:16384,name:'R3 滑行'},{bit:2048,name:'Start 轮速'}],fps:0, fast:false, front:-1, pic0:'', pic1:'', stale:false, ip:'', key:'', devices:[], hint:'', hz:'10', full:false, connected:false, busy:false, error:'', phase:'idle', top:44, menuInset:106},
  onLoad() {
    const ip = wx.getStorageSync('carIP') || ''
    this.setData({ip})
    this.updateMenu()
    this.found = ({ip,port,serviceName}) => {
      if (!validIP(ip || '') || +port !== 8080) return
      const devices = this.data.devices.filter(d => d.ip !== ip)
      devices.push({ip,name:serviceName})
      this.setData({devices, hint:'选择设备或手动输入 IP'})
      const saved = wx.getStorageSync('zedSession')
      if (saved && saved.name === serviceName && saved.ip !== ip && !this.data.key && !this.data.busy && !this.token) this.resume(ip,saved)
    }
    if (wx.onLocalServiceFound) wx.onLocalServiceFound(this.found)
    this.restore = wx.getStorageSync('zedSession')
  },
  // 横竖屏切换后重新避开微信右上角菜单。
  onResize() {
    if (this.padTask) this.resetInput()
    this.updateMenu()
  },
  updateMenu() {
    // 横屏只避让菜单所在的右侧区域，整行无需下移。
    const menu = wx.getMenuButtonBoundingClientRect()
    const {windowWidth} = wx.getWindowInfo ? wx.getWindowInfo() : wx.getSystemInfoSync()
    const inset = windowWidth - menu.left + 8
    this.setData({top:menu.bottom + 8, menuInset:inset > 80 && inset < 210 ? inset : 106})
  },
  onShow() {
    this.visible = true
    if (this.token) return this.poll()
    if (this.restore) {
      const saved = this.restore
      this.restore = null
      this.resume(saved.ip,saved)
    } else this.search()
  },
  onHide() { this.visible = false; this.closePad(); this.stopStream(); clearTimeout(this.timer); this.stopSearch() },
  onUnload() {
    this.onHide()
    clearTimeout(this.decodeTimer)
    clearTimeout(this.staleTimer)
    if (wx.offLocalServiceFound) wx.offLocalServiceFound(this.found)
    this.token = null
    this.serial = (this.serial || 0) + 1
  },
  stopSearch() {
    clearTimeout(this.scanTimer)
    if (this.searching) wx.stopLocalServiceDiscovery({})
    this.searching = false
  },
  search() {
    if (!this.visible || this.searching || this.token) return
    const fallback = () => this.setData({hint:'未发现设备，请检查本地网络权限或手动输入 IP'})
    if (!wx.startLocalServiceDiscovery || !wx.onLocalServiceFound) return fallback()
    this.setData({devices:[],hint:'正在搜索附近的四轮车…'})
    this.searching = true
    wx.startLocalServiceDiscovery({serviceType:'_zedcar._tcp.', fail:() => {this.searching=false;fallback()}})
    this.scanTimer = setTimeout(() => {this.stopSearch(); if (!this.data.devices.length) fallback()},8000)
  },
  choose(e) { if (!this.data.busy) this.setData({ip:e.currentTarget.dataset.ip,key:'',error:''}) },
  edit(e) {
    const name = e.currentTarget.dataset.name
    this.setData({[name]:name === 'key' ? e.detail.value : e.detail.value.trim()})
  },
  // IP 可能已分配给其他设备，核对网关标识后再发送缓存令牌。
  resume(ip,saved) {
    this.setData({busy:true,ip})
    wx.request({url:'http://' + ip + ':8080/api/device',timeout:3000,
      success:({data}) => {
        if (data && data.device === saved.device) this.enter(ip,saved)
      },
      complete:() => { if (!this.token) {this.setData({busy:false});this.search()} }
    })
  },
  connect() {
    const {ip,key,devices} = this.data
    if (!validIP(ip) || !key) return this.setData({error:'请输入 IPv4 地址和独立设备密码'})
    this.setData({busy:true,key:'',error:''})
    wx.request({url:'http://' + ip + ':8080/api/login',method:'POST',data:{password:key},timeout:5000,
      success:({statusCode,data}) => {
        if (statusCode === 200 && data && data.token && data.device) {
          const selected = devices.find(d=>d.ip===ip)
          this.enter(ip,{token:data.token,device:data.device,name:selected && selected.name || ''})
        } else this.setData({error:statusCode===401?'设备密码错误':statusCode===429?'尝试次数过多，请一分钟后再试':'请确认已启动新版微信网关（'+statusCode+'）'})
      },
      fail:e=>this.setData({error:'连接失败 '+e.errMsg}),
      complete:()=>{if(!this.token)this.setData({busy:false})}
    })
  },
  enter(ip,saved) {
    this.stopSearch()
    this.token = saved.token
    this.base = 'http://' + ip + ':8080/api/dataset'
    wx.setStorageSync('zedSession',{...saved,ip})
    this.setData({ip,error:''})
    this.poll()
  },
  logout() {
    wx.request({url:'http://'+this.data.ip+':8080/api/logout',method:'POST',header:{Authorization:'Bearer '+this.token}})
    this.disconnect()
  },
  disconnect() {
    wx.removeStorageSync('zedSession')
    clearTimeout(this.timer)
    this.token = null
    this.serial = (this.serial || 0) + 1
    this.command = false
    this.clearPreview()
    this.surface = null
    this.setData({connected:false,busy:false,full:false,error:'',phase:'idle',hz:'10'})
    this.search()
  },
  // Canvas 直接解码绘制，避免逐帧把整张 base64 图片经 setData 传给视图层。
  prepareCanvas() {
    if (this.surface || this.querying || this.noCanvas || !this.createSelectorQuery) return
    this.querying = true
    this.createSelectorQuery().select('#live').fields({node:true}).exec(res => {
      this.querying = false
      const node = res && res[0] && res[0].node
      if (!node || !this.data.connected) return
      try {
        const ctx = node.getContext('2d')
        if (ctx && node.createImage) this.surface = {node,ctx}
        else this.noCanvas = true
      } catch (_) { this.noCanvas = true }
    })
  },
  drawCanvas(pending, src) {
    const {node,ctx} = this.surface
    const fallback = () => {
      if (this.pendingFrame !== pending) return
      this.surface = null
      this.noCanvas = true
      this.dropFrame(pending.slot)
    }
    try {
      const image = node.createImage()
      pending.image = image
      image.onerror = fallback
      image.onload = () => {
        if (this.pendingFrame !== pending) return
        if (pending.view !== (this.data.full ? 'left' : 'stereo')) return this.dropFrame(pending.slot)
        try {
          if (node.width !== image.width) node.width = image.width
          if (node.height !== image.height) node.height = image.height
          ctx.drawImage(image,0,0)
        } catch (_) { return fallback() }
        this.present(pending)
      }
      this.decodeTimer = setTimeout(fallback, 450)
      image.src = src
    } catch (_) { fallback() }
  },
  // 保持两个网络请求在途，手机只保留最新一张尚未解码的 JPEG。

  stopStream() {
    clearTimeout(this.streamTimer)
    const task = this.socket
    this.socket = null
    if (this.pendingFrame && this.pendingFrame.task === task) {
      clearTimeout(this.decodeTimer)
      this.pendingFrame = null
    }
    this.streaming = false
    this.waiting = null
    this.fpsStart = 0
    if (task) task.close({})
  },
  startStream(view) {
    if (!this.visible || !this.token || this.socket || !wx.connectSocket ||
        !wx.arrayBufferToBase64 || Date.now() < this.retryAt) return
    const task = wx.connectSocket({
      url:'ws://' + this.data.ip + ':8080/api/preview?view=' + view,
      header:{Authorization:'Bearer ' + this.token}, tcpNoDelay:true, complete:()=>{}
    })
    if (!task || !task.onOpen) return
    this.socket = task
    const fallback = () => {
      if (task !== this.socket) return
      this.stopStream()
      this.retryAt = Date.now() + 6000
      this.poll()
    }
    const watch = () => {
      clearTimeout(this.streamTimer)
      this.streamTimer = setTimeout(fallback, 2200)
    }
    watch()
    task.onError(fallback)
    task.onClose(fallback)
    task.onOpen(() => {
      if (task !== this.socket) return
      task.send({data:'next',fail:fallback})
      task.send({data:'next',fail:fallback})
    })
    task.onMessage(({data}) => {
      if (task !== this.socket) return
      if (!(data instanceof ArrayBuffer) || !data.byteLength) return fallback()
      watch()
      this.streaming = true
      task.send({data:'next',fail:fallback})
      this.waiting = {data,view,task}
      this.drawNext()
    })
  },
  drawNext() {
    if (this.pendingFrame || !this.waiting) return
    const {data,view,task} = this.waiting
    this.waiting = null
    if (task !== this.socket) return
    this.stageFrame({preview:wx.arrayBufferToBase64(data),task},view)
  },
  // 始终只更新背面的图片。解码完成前丢弃中间预览帧，不影响网关落盘。
  stageFrame(s, view) {
    if (['idle','closing','error'].includes(s.phase)) return this.clearPreview()
    if (!s.preview || this.pendingFrame || (this.streaming && !s.task)) return
    const stamp = view + ':' + s.frame_ms
    if (s.frame_ms != null && stamp === this.lastStamp) return
    const slot = this.data.front === 0 ? 1 : 0
    const src = 'data:image/jpeg;base64,' + s.preview
    this.pendingFrame = {slot,stamp,view,task:s.task}
    if (this.surface && s.task) return this.drawCanvas(this.pendingFrame, src)
    this.prepareCanvas()
    this.decodeTimer = setTimeout(() => this.dropFrame(slot), 450)
    this.setData({['pic'+slot]:src})
  },
  frameLoaded(e) {
    const slot = Number(e.currentTarget.dataset.slot)
    const pending = this.pendingFrame
    if (!pending || pending.image || pending.slot !== slot) return
    if (pending.view !== (this.data.full ? 'left' : 'stereo')) return this.dropFrame(slot)
    this.present(pending)
  },
  present(pending) {
    clearTimeout(this.decodeTimer)
    this.pendingFrame = null
    this.lastStamp = pending.stamp
    const canvas = !!pending.image
    const patch = {}
    if (!canvas || !this.data.canvas || this.data.stale || this.data.front < 0)
      Object.assign(patch,{front:pending.slot, canvas, stale:false, fast:!!pending.task})
    const now = Date.now()
    if (!this.fpsStart) { this.fpsStart = now; this.frames = 0 }
    else this.frames++
    if (now - this.fpsStart >= 1000) {
      patch.fps = Math.round(this.frames * 1000 / (now - this.fpsStart))
      this.fpsStart = now
      this.frames = 0
    }
    if (Object.keys(patch).length) this.setData(patch)
    this.drawNext()
    // 断流时明确提示，避免把历史画面当作实时画面。
    clearTimeout(this.staleTimer)
    this.staleTimer = setTimeout(() => {this.closePad(); this.setData({stale:true,fps:0})}, 600)
  },
  frameFailed(e) {
    if (this.pendingFrame && !this.pendingFrame.image) this.dropFrame(Number(e.currentTarget.dataset.slot))
  },
  dropFrame(slot) {
    if (!this.pendingFrame || this.pendingFrame.slot !== slot) return
    clearTimeout(this.decodeTimer)
    this.pendingFrame = null
    this.setData({['pic'+slot]:''})
    this.drawNext()
  },
  clearPreview() {
    this.closePad()
    this.stopStream()
    clearTimeout(this.decodeTimer)
    clearTimeout(this.staleTimer)
    this.pendingFrame = null
    this.lastStamp = null
    if (this.data.front !== -1 || this.data.pic0 || this.data.pic1 || this.data.stale)
      this.setData({fps:0,canvas:false,fast:false,front:-1,pic0:'',pic1:'',stale:false})
  },
  // 进入全屏前明确选择；退出、断流或切后台后不自动恢复驾驶。
  choosePad() {
    if (this.data.full) {
      if (!this.data.touchMode) this.toggle()
      return
    }
    if (!this.data.connected || this.data.stale || this.data.front < 0)
      return wx.showToast({title:'请先开启实时预览',icon:'none'})
    if (this.data.cameraOnly) return this.toggle()
    wx.showActionSheet({itemList:['实体手柄 · 仅全屏查看','虚拟手柄 · 手机触控驾驶'],
      success:({tapIndex})=>{
        if (!this.visible || !this.data.connected || this.data.full) return
        this.toggle()
        if (tapIndex === 1) this.openPad()
      }})
  },
  openPad() {
    this.resetInput()
    this.setData({touchMode:true,padReady:false,diagnostic:'',driveInfo:'正在等待底盘回中'})
    const task = wx.connectSocket({url:'ws://'+this.data.ip+':8080/api/pad',
      header:{Authorization:'Bearer '+this.token},tcpNoDelay:true,complete:()=>{}})
    this.padTask = task
    const lost = (event={}) => {
      if (task !== this.padTask) return
      this.closePad()
      const reasons = {
        1008:'登录已失效，请重新登录',4001:'底盘未就绪或已有其他手机控制',
        4002:'ESP32 未确认控制权，请检查串口和实体手柄是否回中',
        4003:'手机与网关之间的控制心跳持续超时',4004:'控制数据格式异常',
        4005:'车辆采集会话已结束'
      }
      const reason = reasons[event.code] || event.errMsg || '控制连接中断，代码 '+(event.code || '未知')
      wx.showModal({title:'虚拟手柄已断开',content:reason+'。退出全屏后可重新选择。',showCancel:false})
    }
    const watch = ms => {
      clearTimeout(this.padTimeout)
      this.padTimeout = setTimeout(()=>lost({code:4003}),ms)
    }
    watch(2200)
    task.onClose(lost)
    task.onError(lost)
    task.onMessage(({data})=>{
      if (task !== this.padTask) return
      watch(850)
      const s = JSON.parse(data)
      // 只有新触摸可重新驱动；控制报文中断不会恢复旧手势。
      if (s.reset || (!s.gear && this.data.padReady)) this.resetInput()
      const ready = !!s.gear && !s.reset
      const info = ready ? s.gear+' 档 · '+(s.diff?'差速':'麦轮')+' · '+(s.brake?'抱闸':'滑行') : (s.reset ? '控制暂停 · 请松开摇杆' : '正在等待底盘回中')
      if (this.data.driveInfo !== info) this.setData({driveInfo:info,padReady:ready})
      this.wheels = s.rpm
      const input = ready && this.visible && this.data.full && !this.data.stale ?
        [...this.axes,this.held | this.pulses | this.swipeBit] : [127,127,127,0]
      this.pulses = 0
      task.send({data:JSON.stringify(input),fail:lost})
    })
  },
  resetInput() {
    this.axes = [127,127,127]
    this.fingers = {}
    this.swipeBit = this.held = this.pulses = 0
    this.swipe = null
    this.setData({moveX:0,moveY:0,turnX:0})
  },
  closePad() {
    clearTimeout(this.padTimeout)
    const task = this.padTask
    this.padTask = null
    if (task) task.close({})
    if (this.data.touchMode) {
      this.resetInput()
      this.setData({touchMode:false,padReady:false,menuOpen:false})
    }
  },
  stick(e) {
    const side = e.currentTarget.dataset.side
    if (!this.data.padReady || !this.padTask) return
    const finger = this.fingers[side]
    if (e.type === 'touchstart') {
      if (finger) return
      const t = e.changedTouches[0]
      this.fingers[side] = {id:t.identifier,x:t.clientX,y:t.clientY}
      return
    }
    if (!finger) return
    const t = e.changedTouches.find(v=>v.identifier===finger.id)
    if (!t) return
    const moving = e.type === 'touchmove'
    if (!moving) delete this.fingers[side]
    // 以落指处为原点，松手仅释放当前摇杆。
    const x = moving ? t.clientX-finger.x : 0
    const y = moving && side==='move' ? t.clientY-finger.y : 0
    const scale = Math.max(1,Math.hypot(x,y)/39)
    const dx = Math.round(x/scale), dy = Math.round(y/scale)
    const axis = d=>Math.round(127+(d<0?127:128)*d/39)
    if (side==='move') {
      this.axes[0]=axis(dx); this.axes[1]=axis(dy)
      this.setData({moveX:dx,moveY:dy})
    } else {
      this.axes[2]=axis(dx)
      this.setData({turnX:dx})
    }
  },
  toggleMenu() {
    // 菜单收起时释放肩键，不打断另一只手的摇杆输入。
    this.held = this.pulses = 0
    this.swipe = null
    this.swipeBit = 0
    this.setData({menuOpen:!this.data.menuOpen,diagnostic:''})
  },
  servoSwipe(e) {
    if (!this.data.touchMode || !this.data.padReady || !this.padTask || this.data.menuOpen) return
    if (e.type === 'touchstart') {
      if (this.swipe) return
      const t = e.changedTouches[0]
      this.swipe = {id:t.identifier,x:t.clientX,y:t.clientY}
      return
    }
    const start = this.swipe
    if (!start) return
    const t = e.changedTouches.find(v=>v.identifier===start.id)
    if (!t && e.type !== 'touchcancel') return
    if (e.type !== 'touchmove') {
      this.swipe = null
      this.swipeBit = 0
      if (e.type === 'touchcancel') this.pulses &= ~192
      return
    }
    // 水平拖动模拟 LB/RB。回到起点附近停止，短划保留一次按下沿。
    const dx = t.clientX-start.x
    const bit = Math.abs(dx) >= 12 && Math.abs(dx) > Math.abs(t.clientY-start.y) ? (dx < 0 ? 64 : 128) : 0
    if (bit !== this.swipeBit) {
      this.swipeBit = bit
      this.pulses = (this.pulses & ~192) | bit
    }
  },
  padKey(e) {
    if (!this.data.padReady) return
    const bit = +e.currentTarget.dataset.bit
    if (e.type==='touchstart') {
      this.held |= bit
      this.pulses |= bit
      if (bit===2048) this.setData({diagnostic:this.data.diagnostic?'':'RPM '+this.wheels.map(n=>n.toFixed(0)).join(' / ')})
    } else this.held &= ~bit
  },
  toggle() { this.closePad(); this.stopStream(); this.setData({full:!this.data.full}); this.poll() },
  control(e) {
    const action = e.currentTarget.dataset.action
    if (this.data.busy) return
    const hz = ['stop','close'].includes(action) ? 10 : Number(this.data.hz)
    if (!(hz > 0 && hz <= 50)) return this.setData({error:'频率需大于 0 且不超过 50 Hz'})
    if (['start','configure'].includes(action) && hz > this.data.cameraFps)
      return this.setData({error:'请先关闭预览，设置目标频率后重开'})
    this.setData({busy:true, error:''})
    this.send(action, hz)
  },
  poll() { if (this.visible && this.token && !this.command) this.send('') },
  send(action,hz) {
    clearTimeout(this.timer)
    // 旧预览响应不能覆盖切换视图或手柄操作后的状态。
    const id = this.serial = (this.serial || 0) + 1
    this.command = !!action
    const view = this.data.full ? 'left' : 'stereo'
    let delay = 1500
    wx.request({
      url:this.base + (action ? '/' + action : '?view=' + (this.streaming ? 'meta' : view) + '&t=' + Date.now()),
      method:action ? 'POST' : 'GET', timeout:4000,
      header:{Authorization:'Bearer ' + this.token, 'content-type':'application/json'},
      data:action ? {hz} : {},
      success:({statusCode,data:s}) => {
        if (id !== this.serial) return
        if (statusCode === 401) { this.disconnect(); this.setData({error:'登录已失效，请重新输入设备密码'}); return }
        if (statusCode !== 200) { this.setData({error:'请求失败 ' + statusCode + '，请核实采集状态'}); return }
        if (action) { delay = 0; return }
        if (!phases[s.phase]) { this.setData({error:'请检查网关版本'}); return }
        if (!this.data.connected) wx.setStorageSync('carIP',this.data.ip)
        const m = s.motion || []
        const recording = ['recording','starting'].includes(s.phase)
        const patch = {connected:true, cameraOnly:!!s.camera_only, cameraFps:s.camera_fps, boardFps:Math.round(s.preview_fps || 0), phase:s.phase, label:phases[s.phase], recording,
          error:s.error || '',
          speed:fmt(m[3],3), yaw:fmt(m[2],3), servo:fmt(m[4],0),
          saved:s.saved, dropped:s.dropped, actual:fmt(s.actual_hz,1), target:s.hz, pad:s.pad_toggle}
        if (!this.data.connected || this.data.target !== s.hz) patch.hz = String(s.hz)
        this.setData(patch)
        this.stageFrame(s,view)
        if (['preview','recording','starting','stopping'].includes(s.phase)) this.startStream(view)
        delay = this.streaming ? 250 : (s.preview ? 15 : 250)
      },
      fail:err => {
        if (id !== this.serial) return
        this.closePad()
        this.setData({error:this.data.ip + ':8080 连接失败，采集状态未知。' + err.errMsg, stale:true, label:'离线',speed:'—',yaw:'—',servo:'—',actual:'—'})
      },
      complete:() => {
        if (id !== this.serial) return
        this.command = false
        if (!this.data.connected && delay === 1500) this.token = null
        this.setData({busy:false})
        if (this.visible && this.token) this.timer = setTimeout(() => this.poll(), delay)
      }
    })
  }
})
