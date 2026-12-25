// Ubuntu 微信预览入口。仅复制页面文件，避免把密钥或采集数据传到微信。
const fs = require('node:fs')
const path = require('node:path')
const os = require('node:os')
const src = path.join(__dirname, 'wechat')
const home = path.join(os.homedir(), '.config', 'zed-car')
async function run() {
  const [mode = 'check', version] = process.argv.slice(2)
  if (!['check','preview','upload'].includes(mode)) throw Error('可用命令 check、preview、upload')
  const config = JSON.parse(fs.readFileSync(path.join(src,'project.config.json')))
  const appid = process.env.WX_APPID || config.appid
  const projectPath = fs.mkdtempSync(path.join(os.tmpdir(),'zed-mini-'))
  try {
    const pages = JSON.parse(fs.readFileSync(path.join(src,'app.json'))).pages
    const files = ['app.json','app.js', ...pages.flatMap(p => ['js','wxml','wxss'].map(ext => p+'.'+ext))]
    for (const file of files) {
      if (!/^(app|pages\/car)\.(js|json|wxml|wxss)$/.test(file)) throw Error('未登记的文件 '+file)
      const dest = path.join(projectPath,file)
      fs.mkdirSync(path.dirname(dest),{recursive:true})
      fs.copyFileSync(path.join(src,file),dest)
      if (file.endsWith('.js')) new (require('node:vm').Script)(fs.readFileSync(dest,'utf8'),{filename:file})
    }
    fs.writeFileSync(path.join(projectPath,'project.config.json'), JSON.stringify({...config,appid}))
    console.log('页面文件及 JS 语法检查通过')
    if (mode === 'check') return
    if (!/^wx[a-f0-9]{16}$/i.test(appid)) throw Error('请先设置 WX_APPID 为真实小程序 AppID')
    const privateKeyPath = path.join(home,'private.'+appid+'.key')
    if (!fs.existsSync(privateKeyPath)) throw Error('请把微信代码上传密钥保存到 '+privateKeyPath)
    if (mode === 'upload' && !version) throw Error('请提供版本号，例如 upload 1.0.0')
    const ci = require(path.join(home,'node_modules/miniprogram-ci'))
    const project = new ci.Project({appid,type:'miniProgram',projectPath,privateKeyPath})
    const options = {project,version:version || '1.0.0',desc:'四轮车双目采集',setting:{es6:true,minify:true}}
    if (mode === 'preview') {
      const qrcodeOutputDest = path.join(home,'preview.png')
      await ci.preview({...options,qrcodeFormat:'image',qrcodeOutputDest})
      console.log('用微信扫码打开小程序',qrcodeOutputDest)
    } else {
      await ci.upload(options)
      console.log('已上传开发版本，请在微信公众平台设置体验版')
    }
  } finally { fs.rmSync(projectPath,{recursive:true,force:true}) }
}
run().catch(e=>{console.error(e.message);process.exitCode=1})
