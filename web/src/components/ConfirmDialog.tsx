import { useState } from "react";
import { Modal } from "./Modal";

interface ConfirmDialogProps {
  title: string;
  description: React.ReactNode;
  confirmLabel: string;
  onConfirm: () => void | Promise<void>;
  onClose: () => void;
  requireText?: string;
  busy?: boolean;
}

export function ConfirmDialog({ title, description, confirmLabel, onConfirm, onClose, requireText, busy }: ConfirmDialogProps) {
  const [text, setText] = useState("");
  return (
    <Modal title={title} onClose={onClose} tone="danger" footer={
      <>
        <button className="btn btn--secondary" type="button" onClick={onClose}>取消操作</button>
        <button className="btn btn--danger" type="button" disabled={busy || (requireText != null && text !== requireText)} onClick={() => void onConfirm()}>
          {busy ? "正在执行…" : confirmLabel}
        </button>
      </>
    }>
      <div className="confirm-copy">{description}</div>
      {requireText != null && <label className="field">
        <span>输入设备名 <strong className="mono">{requireText}</strong> 以确认</span>
        <input autoFocus value={text} onChange={(event) => setText(event.target.value)} autoComplete="off" />
      </label>}
    </Modal>
  );
}
