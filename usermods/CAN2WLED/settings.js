// Completes the CAN2WLED section of the usermod settings page, which the page builds from cfg.json.
// settings_js.py minifies this file during the firmware build; CAN2WLED::appendConfigData() sends the result.
// From the page (settings_um.htm, common.js): d, umCfg, cE(), esc(), addDropdown(), addOption(), addInfo().
// From appendConfigData(): canMaxRules, canNameLength, canFormulaLength, canFormulaErrors (rule index: message).
(() => {
  // ---- bitrate and pins ----
  const bitrate = addDropdown('CAN2WLED', 'br');
  addOption(bitrate, '125 kbit/s', 125000);
  addOption(bitrate, '250 kbit/s', 250000);
  addOption(bitrate, '500 kbit/s', 500000);
  addOption(bitrate, '1 Mbit/s', 1000000);
  addInfo('CAN2WLED:br', 1, 'bitrate');
  addInfo('CAN2WLED:pin[]', 0, 'RX');
  addInfo('CAN2WLED:pin[]', 1, 'TX');

  // ---- elements ----
  // the page creates two fields per setting: [0] = hidden field with the type, [1] = visible field
  const enabledBox = d.getElementsByName('CAN2WLED:enabled')[1];
  const [extHidden, extBox] = d.getElementsByName('CAN2WLED:ext');
  const section = enabledBox.closest('.sec');
  const ruleList = cE('div');
  const addButton = cE('button');
  const removeButton = cE('button');

  // The page has already added plain rows for the rules. They come last in the section and start at its second
  // separator (the first one is at the top of every usermod section). Remove them: this script builds its own.
  const firstRuleSeparator = section.querySelectorAll('hr.sml')[1];
  if (firstRuleSeparator) {
    while (firstRuleSeparator.nextSibling) firstRuleSeparator.nextSibling.remove();
    firstRuleSeparator.remove();
  }

  // ---- extended IDs ----
  // replace the label (the setting's key) and leave an empty line above it
  const extLabel = extHidden.previousSibling;
  extLabel.textContent = ' Allow extended IDs ';
  extLabel.before(cE('br'));

  // ---- rules ----
  // HTML of one field: hidden type field + visible field, named like the page names its own fields
  function fieldHtml(ruleIndex, key, type, value, label, attributes = '') {
    const name = `CAN2WLED:rules:${ruleIndex}:${key}`;
    const isCheckbox = type == 'checkbox';
    const hiddenValue = isCheckbox ? 'false' : type;
    const valueHtml = isCheckbox ? `value="true"${value ? ' checked' : ''}` : `value="${esc(value)}"`;
    return `${label}: <input type="hidden" name="${name}" value="${hiddenValue}">`
         + `<input type="${type}" name="${name}" ${valueHtml} ${attributes}><br>`;
  }

  // like fieldHtml(), for the formula: a box with several lines, looks like "API command" in the preset editor (index.css)
  function formulaHtml(ruleIndex, value) {
    const name = `CAN2WLED:rules:${ruleIndex}:eq`;
    return `Formula<br><input type="hidden" name="${name}" value="text">`
         + `<textarea name="${name}" maxlength="${canFormulaLength}" spellcheck="false" autocapitalize="off" `
         + 'title="e.g. G &amp; 4; the rule runs when the result is > 0" '
         + 'style="width:506px;max-width:calc(100% - 14px);height:7em;padding:5px;font-size:19px;resize:none;outline:0;'
         + `color:#fff;background:#222;border:2px solid #555;border-radius:5px">${esc(value)}</textarea><br>`;
  }

  // show the formula or the data mask and value; disabled fields are not checked by the browser and not saved
  function updateFormulaFields() {
    for (const rule of ruleList.children) {
      const useFormula = rule.querySelector('input[type=checkbox][name$=":rf"]').checked;
      for (const [selector, isShown] of [['.formula', useFormula], ['.data', !useFormula]]) {
        const group = rule.querySelector(selector);
        group.style.display = isShown ? '' : 'none';
        for (const field of group.querySelectorAll('input,textarea')) field.disabled = !isShown;
      }
    }
  }

  // an ID has to fit its rule's format; the "Extended" checkboxes are disabled while extended IDs are not allowed
  function updateIdFields() {
    for (const rule of ruleList.children) {
      const extCheckbox = rule.querySelector('input[type=checkbox][name$=":ex"]');
      const idField = rule.querySelector('input[type=text][name$=":id"]');
      extCheckbox.disabled = !extBox.checked;
      if (extCheckbox.checked) {
        idField.pattern = '0*[01]?[0-9A-Fa-f]{1,7}';
        idField.title = 'hex, up to 1FFFFFFF';
      } else {
        idField.pattern = '0*[0-7]?[0-9A-Fa-f]{1,2}';
        idField.title = 'hex, up to 7FF';
      }
    }
  }

  // "+" is hidden when the list is full, "-" when it is empty
  function updateButtons() {
    addButton.style.display = ruleList.children.length < canMaxRules ? 'inline' : 'none';
    removeButton.style.display = ruleList.children.length ? 'inline' : 'none';
  }

  // after rules were removed: new number in each title, new index in each field name
  function renumberRules() {
    [...ruleList.children].forEach((rule, index) => {
      rule.querySelector('u').textContent = 'Rule ' + (index + 1);
      for (const field of rule.querySelectorAll('input,textarea')) {
        field.name = field.name.replace(/:rules:\d+:/, `:rules:${index}:`);
      }
    });
    updateButtons();
  }

  // add a rule at the end of the list; missing values get their defaults
  function addRule(rule, formulaError) {
    const index = ruleList.children.length;
    const noData = '0000000000000000';
    const idAttributes = 'maxlength="8" style="width:100px"';
    // whole bytes, spaces allowed anywhere
    const dataAttributes = 'pattern="( *[0-9A-Fa-f] *[0-9A-Fa-f]){0,8} *" title="2 hex digits per byte, up to 8 bytes" style="width:250px"';
    ruleList.insertAdjacentHTML('beforeend',
      '<div>'
      + '<hr class="sml">'
      + `<u>Rule ${index + 1}</u>`
      + '<span class="rm" style="cursor: pointer;">&nbsp;&#x2715;</span><br>'
      + fieldHtml(index, 'n', 'text', rule.n ?? '', 'Name', `maxlength="${canNameLength}" style="width:250px"`)
      + fieldHtml(index, 'ps', 'number', rule.ps ?? 0, 'Preset (0 = off)', 'class="s" min="0" max="250"')
      + fieldHtml(index, 'ex', 'checkbox', rule.ex, 'Extended 29-bit ID')
      + fieldHtml(index, 'id', 'text', rule.id ?? '0', 'ID (hex)', idAttributes)
      + fieldHtml(index, 'rf', 'checkbox', rule.rf, 'RaceChrono Formula')
      + '<div class="data">'
      + fieldHtml(index, 'dm', 'text', rule.dm ?? noData, 'Data mask (8 hex bytes)', dataAttributes)
      + fieldHtml(index, 'dv', 'text', rule.dv ?? noData, 'Data value (8 hex bytes)', dataAttributes)
      + '</div>'
      + '<div class="formula">'
      + formulaHtml(index, rule.eq ?? '')
      + (formulaError ? `<i class="warn">Rule is off, formula not valid: ${esc(formulaError)}</i><br>` : '')
      + '</div>'
      + '</div>');
    updateFormulaFields();
    updateIdFields();
    updateButtons();
  }

  // ---- events ----
  // extended IDs switched off: delete the extended rules after asking
  extBox.addEventListener('change', () => {
    const extRules = [...ruleList.querySelectorAll('input[type=checkbox][name$=":ex"]:checked')].map(box => box.parentElement);
    if (!extBox.checked && extRules.length) {
      if (confirm('Any existing extended ID rules will be deleted.')) {
        extRules.forEach(rule => rule.remove());
        renumberRules();
      } else {
        extBox.checked = true;
      }
    }
    updateIdFields();
  });

  ruleList.addEventListener('change', event => {
    // a formula is one line of text: line breaks become spaces
    if (event.target.type == 'textarea') event.target.value = event.target.value.replace(/\s*\n\s*/g, ' ');
    updateFormulaFields();
    updateIdFields();
  });

  // the X after a rule's title removes that rule
  ruleList.addEventListener('click', event => {
    if (!event.target.classList.contains('rm')) return;
    event.target.parentElement.remove();
    renumberRules();
  });

  addButton.type = 'button';
  addButton.textContent = '+';
  addButton.onclick = () => addRule({});

  removeButton.type = 'button';
  removeButton.textContent = '-';
  removeButton.onclick = () => {
    ruleList.lastElementChild?.remove();
    updateButtons();
  };

  // ---- build the section ----
  section.insertAdjacentHTML('beforeend',
    '<i class="warn">'
    + "If a mix of 11-bit and 29-bit CAN ID's are included in the rules, hardware filtering is disabled "
    + "due to a limitation in the ESP's TWAI driver. This may impact performance."
    + '</i><br>');
  section.append(ruleList, addButton, removeButton);
  (umCfg.CAN2WLED.rules || []).forEach((rule, index) => addRule(rule, canFormulaErrors[index]));
  updateButtons();

  // ---- usermod off: grey out and lock everything after its checkbox and line break ----
  // (inert, because disabled fields would not be saved)
  const lineBreak = enabledBox.nextElementSibling;
  const lockable = cE('div');
  while (lineBreak.nextSibling) lockable.append(lineBreak.nextSibling);
  section.append(lockable);

  function updateLock() {
    lockable.inert = !enabledBox.checked;
    lockable.style.opacity = enabledBox.checked ? 1 : 0.4;
  }
  enabledBox.addEventListener('change', updateLock);
  updateLock();
})();
