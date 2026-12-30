export type TabId = 'mounts' | 'tags' | 'system' | 'browse';

export interface MountProfile {
  id: string;
  kind: string;
  label: string;
  host: string;
  port: number;
  share: string;
  subpath: string;
  username: string;
  guest: boolean;
  connected: boolean;
}

export interface StatusResponse {
  version: string;
  mode: string;
  lan_ip: string;
  connected_profile_id: string;
  connected_profile_ids: string[];
  vault_unlocked: boolean;
  vault_dont_ask_again: boolean;
  vault_threat_model: string;
  connection_history: string[];
  profiles: MountProfile[];
}

export interface TagSummary {
  key: string;
  name: string;
  sample_count: number;
}

export interface LocalDrive {
  id: string;
  label: string;
  read_only: boolean;
  has_space_info: boolean;
  free_bytes: number;
  total_bytes: number;
}

export interface DriveEntry {
  id: string;
  name: string;
  is_dir: boolean;
  size: number;
  modified_unix: number;
}

export interface BrowseResponse {
  ok: boolean;
  drive_id: string;
  label: string;
  read_only: boolean;
  rel_path: string;
  has_more: boolean;
  entries: DriveEntry[];
  error?: string;
}

export type UploadState = 'queued' | 'uploading' | 'done' | 'conflict' | 'error' | 'cancelled';

export interface UploadJob {
  id: number;
  driveId: string;
  targetDir: string;
  file: File;
  name: string;
  pct: number;
  state: UploadState;
  overwrite: boolean;
  error: string;
  xhr: XMLHttpRequest | null;
}

export interface StatusBannerMsg {
  text: string;
  tone: '' | 'err' | 'warn';
}
