'use strict';

// Messages returned by the outline, mission planning and design reference routes.
const docErrors = new Map([
  ['大纲格式不对', 'Invalid outline format.'],
  ['大纲里的编号重复或无效，请刷新后重试', 'The outline contains duplicate or invalid IDs. Refresh and try again.'],
  ['大纲里没有这一项（可能刚被改过或还没保存），请刷新', 'This item is missing from the saved outline. It may have changed or the author may still be editing it. Refresh to check.'],
  ['评分是 1 到 5 的整数', 'Choose a whole-number rating from 1 to 5.'],
  ['只有开发者能改大纲设置', 'Only developers can change outline settings.'],
  ['没有这份大纲', 'This outline does not exist.'],
  ['缺少版本号，请刷新后重试', 'The version number is missing. Refresh and try again.'],
  ['这份大纲刚被别人改过或已经删掉了：刷新看看最新版', 'Someone changed or deleted this outline. Refresh to see the latest version.'],
  ['新大纲的版本号应为 0', 'A new outline must start at version 0.'],
  ['别人刚好也新建了一份大纲：请再点一次保存', 'Someone created another outline at the same time. Select Save again.'],
  ['别人刚保存过（或删掉了）这份大纲，你的改动没有存上：刷新看看最新版再改', 'Someone saved or deleted this outline before your changes could be saved. Refresh to see the latest version before editing again.'],

  ['只有本组成员能删除关卡', 'Only members of this group can delete missions.'],
  ['这一关已经被删掉了，请刷新', 'This mission was deleted. Refresh to update the list.'],
  ['关卡名不能为空', 'Enter a mission name.'],
  ['关卡状态无效', 'Invalid mission status.'],
  ['要插在后面的那一关已经被删掉了，请刷新', 'The mission you wanted to insert this after was deleted. Refresh to choose a new position.'],
  ['这个组的关卡已达上限', 'This group has reached its mission limit.'],
  ['需要关卡编号', 'A mission ID is required.'],
  ['移动方向无效', 'Invalid move direction.'],
  ['这条剧情关卡不存在，请刷新', 'This story mission no longer exists. Refresh to update the list.'],
  ['顺序正在变动，请刷新后重试', 'The mission order is changing. Refresh and try again.'],
  ['没有这一关', 'The selected mission does not exist.'],

  ['大纲步骤无效', 'Invalid outline step selection.'],
  ['关卡编号无效', 'Invalid mission ID selection.'],
  ['只有本组成员能删除设定', 'Only members of this group can delete design entries.'],
  ['这条设定已经被删掉了，请刷新', 'This design entry was deleted. Refresh to update the list.'],
  ['需要设定编号', 'A design entry ID is required.'],
  ['名称不能为空', 'Enter a name.'],
  ['分类无效', 'Invalid category.'],
  ['状态无效', 'Invalid status.'],
  ['这个组的设定已达上限', 'This group has reached its limit for design entries.'],

  ['操作太频繁了，请过一会儿再试', 'Too many changes in a short time. Wait a moment and try again.'],
  ['请先登录', 'Please sign in first.'],
]);

const docLimits = [
  [/^任务线最多 (\d+) 条$/, 'An outline can contain up to $1 world lines.'],
  [/^时间段最多 (\d+) 个$/, 'An outline can contain up to $1 time periods.'],
  [/^每条任务线最多 (\d+) 步$/, 'A world line can contain up to $1 steps.'],
  [/^每组最多 (\d+) 份大纲$/, 'Each group can have up to $1 outlines.'],
];

function DocErrorEnglish(message, status) {
  if (!message) return status ? 'HTTP ' + status : 'Request failed.';
  const exact = docErrors.get(message);
  if (exact) return exact;
  for (const [pattern, english] of docLimits) {
    if (pattern.test(message)) return message.replace(pattern, english);
  }
  const conflict = /^(这一关|这条设定)刚被 (.+) 改过，你的改动没有存上$/u.exec(message);
  if (conflict) {
    const author = conflict[2] === '别人' ? 'Another editor' : conflict[2];
    const item = conflict[1] === '这一关' ? 'mission' : 'design entry';
    return author + ' just edited this ' + item + '. Your changes have not been saved.';
  }
  return message;
}
