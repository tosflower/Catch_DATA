# 从本地上传到 GitHub，再从 GitHub 部署到本地

适用于 Ubuntu 和 Bash。首次上传依次看第 1～4 节，日常修改看第 5 节，换电脑看第 1、6 节。这里的部署指获取和更新源码，编译、烧录和启动服务另见 [项目 README](README.md)。

## 1. 每台电脑配置一次 SSH

先检查工具和已有公钥。

```bash
git --version
ssh -V
ls -l ~/.ssh/*.pub
```

缺少工具时运行 `sudo apt update && sudo apt install git openssh-client`。

本机已有 `~/.ssh/id_ed25519.pub`，可直接复用。仅当没有可用密钥时才执行下面的生成命令。建议设置口令，出现覆盖提示时选择 n。

```bash
ssh-keygen -t ed25519 -C "你的邮箱"
```

以下使用默认 Ed25519 密钥。若使用其他文件名，同步替换私钥和公钥路径。

```bash
# 当前终端没有可用的代理时启动一个
ssh-add -l || eval "$(ssh-agent -s)"
ssh-add ~/.ssh/id_ed25519
cat ~/.ssh/id_ed25519.pub
```

复制输出的整行公钥，打开 [GitHub SSH 设置](https://github.com/settings/keys)，选择 **New SSH key**，填写电脑名称，类型选 **Authentication Key**，粘贴并保存。只上传以 .pub 结尾的公钥，私钥留在本机。

```bash
ssh -T git@github.com
```

首次连接先对照 [GitHub 官方主机指纹](https://docs.github.com/en/authentication/keeping-your-account-and-data-secure/githubs-ssh-key-fingerprints)，匹配后输入 yes。看到 `Hi 用户名!` 和认证成功提示，核对账号是否正确。成功时退出码也可能是 1，见 [GitHub SSH 测试说明](https://docs.github.com/en/authentication/connecting-to-github-with-ssh/testing-your-ssh-connection)。

## 2. 确认本地仓库和提交人

```bash
cd /home/lee/micro-ROS
git rev-parse --show-toplevel
git status -sb
git remote -v
```

确认输出的仓库根目录与目标项目一致。若提示“不是 git 仓库”且已有 .git，请先在本机终端确认目录和访问权限，保留原有 .git。仅对确认没有 Git 历史的全新项目执行以下命令。

```bash
git init
git symbolic-ref HEAD refs/heads/main
```

将下方姓名和邮箱换成自己的信息。邮箱可使用 GitHub 邮箱设置中提供的 noreply 地址。以下配置只影响当前仓库，想对所有仓库生效可在 config 后加 --global。

```bash
git config user.name "你的名字"
git config user.email "你的提交邮箱"
git config --get user.name
git config --get user.email
```

提交人信息决定提交记录中的署名，SSH 密钥决定登录哪个 GitHub 账号。

## 3. 连接 GitHub 远程仓库

首次发布可在 [GitHub 新建仓库](https://github.com/new)，选择可见性，留空 README、许可证和 .gitignore。已有仓库可从 **Code → SSH** 复制地址。把下方地址替换成实际地址，同一终端中执行。

```bash
REMOTE_URL='git@github.com:你的用户名或组织名/仓库名.git'
git remote -v
```

根据输出二选一。已有 origin 且地址正确时跳过两条命令。

```bash
# 没有 origin 时添加
git remote add origin "$REMOTE_URL"
```

```bash
# 已有 origin 且确认需要切换目标时修改
git remote set-url origin "$REMOTE_URL"
```

```bash
git remote -v
git ls-remote origin
```

最后一条命令成功且没有输出通常表示远端为空。若远端已有提交而本地项目是独立初始化的，先按第 6 节克隆到新目录，再复制需要的源码并按第 5 节提交。不要复制 .git 或强制覆盖远端。

## 4. 首次上传到空仓库

先检查 .gitignore 和待提交文件。本项目目录中有 .aws、构建目录、APK 和 ZIP，注意排除凭据、私钥及无需发布的产物。已有提交也会随分支一起推送，.gitignore 无法清除历史中的敏感文件。

```bash
git status --short
git add --dry-run .
```

确认预览中所有文件都要发布后，在仓库根目录执行以下命令。如只上传部分文件，按第 5 节指定路径。已有提交且工作区干净时直接推送即可。

```bash
git add .
git diff --cached --stat
git diff --cached
git commit -m "初始化项目源码和文档"
```

```bash
# 确认当前分支名称非空，再推送同名分支并建立跟踪关系
git branch --show-current
git push -u origin HEAD
git status -sb
git branch -vv
```

打开 GitHub 对应分支，核对最新提交和文件。参考 [GitHub 本地项目上传指南](https://docs.github.com/en/migrations/importing-source-code/using-the-command-line-to-import-source-code/adding-locally-hosted-code-to-github)。

## 5. 日常个人修改、提交和上传

开始工作前确认当前分支和工作区状态。已有未提交修改时先保存修改，再同步。

```bash
git status -sb
git pull --ff-only
```

编辑并保存文件后执行以下命令。示例只提交 README.md，按实际修改替换路径。

```bash
git status --short
git diff
git add -- README.md
git diff --cached
git commit -m "更新项目运行说明"
git push
git log -1 --oneline
git status -sb
```

- `git add` 选择本次提交的文件，`git commit` 保存本地版本，`git push` 上传已提交的版本。
- 已有提交的仓库中，误暂存可用 `git restore --staged -- README.md`，保留本地编辑。
- 需要个人分支时，在编辑前执行 `git switch -c feature/update-readme`，首次推送用 `git push -u origin HEAD`，然后在 GitHub 发起 Pull Request。

## 6. 从 GitHub 部署源码到本地

新电脑先完成第 1 节。在目标父目录下克隆，示例使用新目录，避免覆盖现有项目。替换 SSH 地址后执行。

```bash
cd ~
git clone git@github.com:你的用户名或组织名/仓库名.git micro-ROS-from-github
cd micro-ROS-from-github
git remote -v
git branch -a
git log -1 --oneline
git status -sb
```

克隆默认检出远端默认分支。如需其他分支，例如 dev，确认列表中有 origin/dev 后执行 `git switch dev`。计划在这台电脑提交时按第 2 节设置署名。

已克隆的机器后续更新时，在对应仓库内执行以下命令。先确认分支正确且工作区干净。

```bash
git status -sb
git pull --ff-only
git log -1 --oneline
```

## 7. 常见问题

| 提示 | 处理方式 |
| --- | --- |
| Permission denied (publickey) | 用 `ssh-add -l` 检查密钥，用 `ssh -T git@github.com` 核对账号。多密钥时可用 `ssh -o IdentitiesOnly=yes -i ~/.ssh/id_ed25519 -T git@github.com` 单独测试。 |
| Repository not found | 检查 `git remote -v` 中的所有者、仓库名和当前账号访问权限。 |
| no upstream branch | 确认当前分支和远端正确后执行 `git push -u origin HEAD`。 |
| non-fast-forward | 运行 `git fetch origin` 和 `git log --oneline --graph --all -15` 查看分叉。若本地仅落后，执行 `git pull --ff-only`。 |
| 双方都有新提交 | 确认历史同源、工作区干净且已设置上游后，用 `git merge @{u}` 合并。冲突时编辑冲突文件，按路径 git add 后执行 `git commit` 和 `git push`。合并未完成时可用 `git merge --abort` 取消。 |
