import { useT } from '../../state/hooks';
import { useUi } from '../../state/ui';
import { Dialog, DialogButton } from './Dialog';

/** Asks before something that cannot be undone (askConfirm in state/ui). */
export function ConfirmDialog() {
  const t = useT();
  const request = useUi((state) => state.confirm);
  if (!request) return null;
  const close = () => useUi.setState({ confirm: null });
  return (
    <Dialog
      title={request.title}
      onClose={close}
      testId="confirm-dialog"
      footer={
        <>
          <DialogButton onClick={close}>{t('common.cancel')}</DialogButton>
          <DialogButton
            primary={!request.danger}
            danger={request.danger}
            autoFocus
            testId="confirm-ok"
            onClick={() => {
              close();
              request.onConfirm();
            }}
          >
            {request.confirm}
          </DialogButton>
        </>
      }
    >
      <p className="selectable px-5 py-4 text-[13px] leading-relaxed text-muted">{request.body}</p>
    </Dialog>
  );
}
