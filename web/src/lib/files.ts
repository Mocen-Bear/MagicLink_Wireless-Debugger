import {
  parseElf,
  normalizeFlashSegments,
  findSymbol,
  type Segment
} from '../elf';
import { dwarfVariables, type Variable } from '../dwarf';
import { firmwareDigest } from '../ota';

export type VariableRow = { variable: Variable; label: string };
export type ParsedTargetFile = {
  name: string;
  size: number;
  segments: Segment[];
  variables: Variable[];
  variableRows: VariableRow[];
  dwarfMessage: string;
  rttAddress: string;
};

type FileSource = Pick<File, 'name' | 'size' | 'arrayBuffer'>;

export async function parseTargetFile(
  file: FileSource
): Promise<ParsedTargetFile> {
  const buffer = await file.arrayBuffer();
  const segments = normalizeFlashSegments(parseElf(buffer), 1024);
  let variables: Variable[] = [];
  const variableRows: VariableRow[] = [];
  let dwarfMessage: string;
  try {
    variables = dwarfVariables(buffer);
    const flatten = (variable: Variable, prefix = '') => {
      variableRows.push({
        variable,
        label: `${prefix}${variable.name} · ${variable.type} · ${variable.file}${variable.reason ? ' · ' + variable.reason : ''}`
      });
      for (const child of variable.children ?? [])
        flatten(child, prefix + '　');
    };
    for (const variable of variables) flatten(variable);
    dwarfMessage = `已读取 ${variables.length} 个变量；仅固定地址可观测`;
  } catch (error) {
    variables = [];
    variableRows.length = 0;
    dwarfMessage = error instanceof Error ? error.message : String(error);
  }
  let rttAddress = '';
  try {
    const address = findSymbol(buffer, '_SEGGER_RTT');
    if (address !== undefined) rttAddress = '0x' + address.toString(16);
  } catch {
    // Optional symbols must not prevent flashing an otherwise valid ELF.
  }
  return {
    name: file.name,
    size: file.size,
    segments,
    variables,
    variableRows,
    dwarfMessage,
    rttAddress
  };
}

export async function parseFirmwareFile(file: FileSource, capacity: number) {
  // Reject oversized files before allocating their complete contents.
  if (file.size < 288 || file.size > capacity)
    throw Error('固件大小不符合 OTA 分区容量');
  const bytes = new Uint8Array(await file.arrayBuffer());
  return {
    name: file.name,
    size: file.size,
    digest: firmwareDigest(bytes, capacity)
  };
}
