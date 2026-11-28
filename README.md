# Sofle RGB (ProMicro nRF52840) ZMK 蓝牙固件配置

本目录已按你当前的实际焊接配置（**`JP_LED` 短接 + `J4=BL` + `J6=BYP` + 单边 29 颗 `SK6812 MINI-E` + `0.91"` OLED + `EC11` 旋钮**）完整配好，支持 **蓝牙 5.0 / USB 有线双模** 与 **ZMK Studio 网页实时改键**。

## 一、 2 分钟在线编译出 `.uf2` 固件（无需本地装编译器）
1. 在 GitHub 上新建一个仓库（例如 `zmk-config-sofle-rgb`，公开或私有均可）。
2. 将本目录（`zmk-config-sofle-rgb`）下的全部文件（包括 `.github/`、`build.yaml`、`config/`）上传/推送到该 GitHub 仓库。
3. 打开仓库顶部的 **Actions** 页面，等待约 **2 分钟** 出现绿色对勾 ✅。
4. 点击最新的编译记录，下载底部的 **`firmware`** 压缩包并解压，里面会包含 3 个刷机文件：
   - `sofle_left-nice_nano_v2-zmk.uf2`（**左手主控**）
   - `sofle_right-nice_nano_v2-zmk.uf2`（**右手主控**）
   - `settings_reset-nice_nano_v2-zmk.uf2`（蓝牙配对重置固件，左右手连不上时才用）

## 二、 拖入 U 盘 10 秒刷机步骤
1. 用 Type-C 数据线把**左手板**连上电脑（先不要插 TRRS 线），**快速双击复位键 `RESET`**（或用镊子连续短接 `RST` 与 `GND` 两下）。
2. 电脑会弹出一个名为 **`NICENANO`** 的 U 盘。
3. 直接把 `sofle_left-nice_nano_v2-zmk.uf2` 拖进该 U 盘，U 盘会自动弹出并重启，左手刷机完成！
4. 同样方法连接**右手板**，双击复位键，拖入 `sofle_right-nice_nano_v2-zmk.uf2` 即可。

## 三、 后续网页实时改键
- 左手已开启 **ZMK Studio**，用 Type-C 连电脑后，在 Chrome / Edge 浏览器打开 https://zmk.studio ，同时按住 **LOWER + RAISE** 进入 `ADJUST` 层按右上角解锁键，即可直接可视化改键！

## 四、 安全亮度说明
- 因为你短接了 `JP_LED`（由主控板载 3.3V LDO 直接带 29 颗灯珠），`config/sofle.conf` 中已安全锁死 **`CONFIG_ZMK_RGB_UNDERGLOW_BRT_MAX=25`**（默认启动亮度 15%），既能清晰亮灯又不会过载掉蓝牙。
