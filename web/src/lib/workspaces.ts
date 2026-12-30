export const workspaces = [
  {
    href: '/',
    title: '探针',
    description: '连接目标、加载固件与配置变量采样。',
    icon: 'M13 2 4 14h7l-1 8 10-12h-7z',
    tabs: [
      { id: 'control', title: '目标控制' },
      { id: 'firmware', title: '固件与符号' },
      { id: 'variables', title: '变量采样' }
    ]
  },
  {
    href: '/terminal',
    title: '终端',
    description: '查看日志、绘制实时波形与配置数据通道。',
    icon: 'M4 4h16v16H4z M7 8l3 3-3 3 M13 15h4',
    tabs: [
      { id: 'display', title: '显示配置' },
      { id: 'logs', title: '日志' },
      { id: 'plot', title: '绘图' },
      { id: 'channels', title: '通道配置' }
    ]
  },
  {
    href: '/device',
    title: '设备',
    description: '管理 MagicLink 的状态、网络与固件。',
    icon: 'M4 7h16 M4 17h16 M8 4v6 M16 14v6',
    tabs: [
      { id: 'overview', title: '概览' },
      { id: 'network', title: '网络' },
      { id: 'update', title: '固件更新' }
    ]
  }
];
export type Workspace = (typeof workspaces)[number];
export function tabHref(workspace: Workspace, tab: string) {
  return `/#${workspace.href}?tab=${tab}`;
}
export function activeTab(
  workspace: Workspace,
  url: URL,
  state?: App.PageState
) {
  const query = url.hash.includes('?')
    ? url.hash.slice(url.hash.indexOf('?') + 1)
    : url.search;
  const requested =
    state?.section?.workspace === workspace.href
      ? state.section.id
      : new URLSearchParams(query).get('tab');
  return (
    workspace.tabs.find((tab) => tab.id === requested)?.id ??
    workspace.tabs[0].id
  );
}
