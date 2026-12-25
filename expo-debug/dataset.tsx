import { useFocusEffect } from 'expo-router';
import { useCallback, useRef, useState } from 'react';
import { AppState, Image, Modal, Pressable, StatusBar, Text, TextInput, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import ZoomableImage from '@/ui/zoomable-image';
import { useGateway } from '@/providers/gateway-provider';
import { ActionButton, Screen, StatusBanner } from '@/ui/primitives';
import { useThemeColors } from '@/ui/tokens';

const names = {
  idle: '未开启', opening: '正在连接相机和底盘', preview: '实时预览',
  starting: '正在准备记录', recording: '采集中', stopping: '正在保存', closing: '正在关闭', error: '设备异常',
};
type Snapshot = {
  phase: keyof typeof names; preview?: string; motion?: number[];
  view?: 'left' | 'stereo'; frame_ms?: number;
  actual_hz?: number | null; pad_toggle?: boolean;
  folder: string; hz: number; saved: number; dropped: number; error: string;
};

export default function DatasetScreen() {
  const colors = useThemeColors();
  const insets = useSafeAreaInsets();
  const [full, setFull] = useState(false);
  const leftOnly = useRef(false);
  // 保持原有轮询和录制会话，切换时由网关返回单目或双目图像。
  const showLeft = (enabled: boolean) => {
    leftOnly.current = enabled;
    setFull(enabled);
  };
  const { connectedBase, authToken } = useGateway();
  const [data, setData] = useState<Snapshot>();
  const [draftHz, setHz] = useState<string | null>(null);
  const hz = draftHz ?? String(data?.hz ?? 10);
  const [busy, setBusy] = useState(false);
  const [problem, setProblem] = useState('');
  const [offline, setOffline] = useState(true);
  const pending = useRef(false);
  const request = useCallback(async (action?: string, value = 10) => {
    if (!authToken) throw new Error('请先连接网关');
    const abort = new AbortController();
    const timer = setTimeout(() => abort.abort(), 4000);
    try {
      const view = leftOnly.current ? 'left' : 'stereo';
      const response = await fetch(connectedBase + '/api/dataset' + (action ? '/' + action : '?view=' + view + '&t=' + Date.now()), {
        method: action ? 'POST' : 'GET',
        headers: { Authorization: 'Bearer ' + authToken, 'Content-Type': 'application/json' },
        body: action ? JSON.stringify({ hz: value }) : undefined, signal: abort.signal,
      });
      if (response.status === 404) throw new Error('当前网关未启用数据集接口，请启动采集网关');
      if (response.status === 401) throw new Error('登录已过期，请重新连接');
      if (!response.ok) throw new Error('网关请求失败（' + response.status + '）');
      return await response.json() as Snapshot;
    } finally {
      clearTimeout(timer);
    }
  }, [authToken, connectedBase]);

  // 仅前台、当前页面轮询。退出页面不会误停正在保存的序列。
  useFocusEffect(useCallback(() => {
    let live = true;
    let timer: ReturnType<typeof setTimeout>;
    setOffline(true);
    setData(undefined);
    const poll = async () => {
      let delay = 700;
      if (AppState.currentState === 'active' && !pending.current) {
        try {
          const state = await request();
          if (live && !pending.current) {
            setData(state);
            setOffline(false);
            delay = state.preview ? 200 : 500;
          }
        } catch (e) {
          if (live) { setOffline(true); setProblem(String(e)); }
          delay = 1500;
        }
      }
      if (live) timer = setTimeout(poll, delay);
    };
    void poll();
    return () => { live = false; clearTimeout(timer); leftOnly.current = false; setFull(false); };
  }, [request]));

  const control = async (action: string) => {
    if (pending.current) return;
    pending.current = true;
    setBusy(true);
    setProblem('');
    try {
      await request(action, ['open', 'configure', 'start'].includes(action) ? Number(hz) : 10);
      setHz(null);
      setData(await request());
    } catch (e) { setProblem(String(e)); }
    finally { pending.current = false; setBusy(false); }
  };
  const phase = data?.phase;
  const recording = phase === 'recording' || phase === 'starting';
  const ready = phase === 'preview';
  const valid = Number(hz) > 0 && Number(hz) <= 50;
  const dirty = ready && Number(hz) !== data?.hz;
  const rateText = data?.actual_hz == null ? '—' : data.actual_hz.toFixed(1);
  const padText = data?.pad_toggle ? (recording ? 'A 停止' : 'A 开始') : 'A 键需更新固件';
  const metrics = ['前进 m/s', '左移 m/s', '偏航 rad/s', '速率 m/s', '舵机目标 °'];
  const uri = data?.preview && !offline ? 'data:image/jpeg;base64,' + data.preview : '';
  const stereo = data?.view !== 'left' && uri;
  const left = data?.view === 'left' && uri;
  return (
    <Screen wide>
      <Modal visible={full} presentationStyle="fullScreen" animationType="fade"
        supportedOrientations={['portrait', 'landscape-left', 'landscape-right']}
        statusBarTranslucent navigationBarTranslucent onRequestClose={() => showLeft(false)}>
        <View style={{ flex: 1, backgroundColor: '#000', justifyContent: 'center' }}>
          {full && <StatusBar hidden />}
          {left ? <ZoomableImage uri={left} tag={data?.frame_ms} hideControls />
            : <Text style={{ color: '#fff', textAlign: 'center' }}>
              {offline ? '网关已断开' : data?.error || (data && !data.view ? '请重启新版采集网关' : '等待左目画面…')}
            </Text>}
          <View pointerEvents="box-none" style={{ position: 'absolute', top: Math.max(12, insets.top),
            left: insets.left + 14, right: insets.right + 14, flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between' }}>
            <Text pointerEvents="none" style={{ backgroundColor: '#000B', color: '#fff', borderRadius: 12, padding: 9 }}>
              {offline ? '网关离线' : phase && names[phase]}{!offline && data ? ' · ' + data.saved + ' 对 / ' + data.saved * 2 + ' 张' : ''}
            </Text>
            <Pressable accessibilityRole="button" accessibilityLabel="退出左目全屏" onPress={() => showLeft(false)}
              style={{ borderRadius: 22, paddingHorizontal: 16, height: 44, justifyContent: 'center', backgroundColor: '#000B' }}>
              <Text style={{ fontWeight: '600', color: '#fff' }}>退出全屏</Text>
            </Pressable>
          </View>
          {/* 悬浮信息不拦截缩放、拖动和双击手势。速度顺序与 body_velocity 一致。 */}
          {!offline && data && <View pointerEvents="none" style={{ position: 'absolute',
            bottom: Math.max(12, insets.bottom), left: insets.left + 10, right: insets.right + 10, alignItems: 'center' }}>
            <View style={{ width: '100%', maxWidth: 590, borderRadius: 14, backgroundColor: '#050C17D9', padding: 10, gap: 8 }}>
              <View style={{ flexDirection: 'row' }}>
                {[
                  ['线速度 m/s', data.motion?.[3]?.toFixed(3)],
                  ['角速度 rad/s', data.motion?.[2]?.toFixed(3)],
                  ['舵机目标 °', data.motion?.[4]?.toFixed(0)],
                ].map(([label, value]) => <View key={label} style={{ flex: 1, alignItems: 'center' }}>
                  <Text style={{ fontSize: 12, color: '#CBDAEA' }}>{label}</Text>
                  <Text style={{ color: '#FFF', fontSize: 20, fontWeight: '700', fontVariant: ['tabular-nums'] }}>{value ?? '—'}</Text>
                </View>)}
              </View>
              <View style={{ flexDirection: 'row', justifyContent: 'space-around', flexWrap: 'wrap', gap: 4 }}>
                <Text style={{ color: '#D5E3F0', fontVariant: ['tabular-nums'] }}>设定 {data.hz} Hz · 实际 {rateText} Hz</Text>
                <Text style={{ color: recording ? '#FF9696' : '#78EAC7', fontWeight: '600' }}>{padText}</Text>
              </View>
            </View>
          </View>}
        </View>
      </Modal>
      <View style={{ gap: 12 }}>
        <View style={{ flexDirection: 'row', alignItems: 'center', gap: 8 }}>
          <View style={{ width: 10, height: 10, borderRadius: 5, backgroundColor: offline ? colors.tertiaryLabel : recording ? colors.destructive : colors.success }} />
          <Text style={{ color: colors.label, fontWeight: '700', fontSize: 18, flex: 1 }}>
            {offline ? '等待网关' : phase && names[phase]}
          </Text>
          <Text style={{ color: colors.secondaryLabel }}>ZED 2i · 720p</Text>
        </View>
        <View style={{ borderRadius: 14, overflow: 'hidden', backgroundColor: '#101720', aspectRatio: 32/9, justifyContent: 'center' }}>
          {stereo ? <Image source={{ uri: stereo }} resizeMode="contain" fadeDuration={0} style={{ width: '100%', height: '100%' }} />
            : <Text style={{ color: '#B7C6D9', textAlign: 'center' }}>双目预览 · 左 / 右</Text>}
          {!!stereo && <Pressable accessibilityRole="button" accessibilityLabel="左目全屏查看"
            disabled={busy || dirty}
            onPress={() => showLeft(true)}
            style={{ position: 'absolute', left: 0, width: '50%', height: '100%', justifyContent: 'flex-end', alignItems: 'flex-start', padding: 6 }}>
            <Text style={{ color: '#fff', backgroundColor: '#000A', fontWeight: '600', borderRadius: 7, padding: 6 }}>左目全屏</Text>
          </Pressable>}
        </View>
        <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 8 }}>
          {metrics.map((label, i) => (
            <View key={label} style={{ minWidth: 90, flexGrow: 1, backgroundColor: colors.surface, padding: 12, borderRadius: 12 }}>
              <Text style={{ fontSize: 12, color: colors.secondaryLabel }}>{label}</Text>
              <Text style={{ fontVariant: ['tabular-nums'], fontSize: 19, fontWeight: '600', color: colors.label }}>
                {offline || !data?.motion ? '—' : data.motion[i].toFixed(i === 4 ? 0 : 3)}
              </Text>
            </View>
          ))}
        </View>
      </View>
      <View style={{ gap: 12 }}>
        <View style={{ flexDirection: 'row', alignItems: 'center', gap: 12 }}>
          <Text style={{ color: colors.label, flex: 1 }}>采集频率（0 &lt; Hz ≤ 50）</Text>
          <TextInput accessibilityLabel="采集频率" keyboardType="decimal-pad" value={recording ? String(data?.hz) : hz}
            editable={!recording && !busy} onChangeText={setHz} style={{ fontSize: 18, textAlign: 'center', padding: 10, width: 82, backgroundColor: colors.input, color: colors.label, borderRadius: 12 }} />
        </View>
        {dirty && <ActionButton label="应用频率后可用手柄开始" variant="outlined" disabled={!valid || busy || offline} onPress={() => void control('configure')} />}
        {(ready || recording) && <Text style={{ color: colors.secondaryLabel }}>{padText} · 设定 {data?.hz} Hz · 实际 {rateText} Hz</Text>}
        <Text style={{ color: colors.secondaryLabel }}>已保存 {data?.saved ?? 0} 对　跳过 {data?.dropped ?? 0} 对</Text>
        {!!data?.folder && <Text selectable style={{ color: colors.secondaryLabel }}>datasets/{data.folder}</Text>}
        {!!(problem || data?.error) && <StatusBanner message={problem || data?.error || ''} tone="danger" />}
        {recording ? <ActionButton label="停止采集并保存" destructive disabled={busy || offline} onPress={() => void control('stop')} />
          : ready ? <>
            <ActionButton label="开始采集" disabled={busy || offline || !valid} onPress={() => void control('start')} />
            <ActionButton variant="outlined" label="关闭预览" disabled={busy || offline} onPress={() => void control('close')} />
          </> : <ActionButton label="开启预览" disabled={!valid || busy || offline || (phase !== 'idle' && phase !== 'error')} onPress={() => void control('open')} />}
        <Text style={{ color: colors.secondaryLabel, lineHeight: 20 }}>用手柄驾驶。退出页面或手机断网后，电脑仍会继续录制。请在离开前停止采集。</Text>
      </View>
    </Screen>
  );
}
