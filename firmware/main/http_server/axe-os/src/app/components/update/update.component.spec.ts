import { ComponentFixture, TestBed } from '@angular/core/testing';

import { UpdateComponent } from './update.component';
import { ModalComponent } from '../modal/modal.component';
import { CheckboxComponent } from '../checkbox/checkbox.component';
import { FormsModule } from '@angular/forms';
import { ProgressbarComponent } from '../progressbar/progressbar.component';
import { provideHttpClient, HttpErrorResponse, HttpResponse } from '@angular/common/http';
import { provideToastr } from 'ngx-toastr';
import { getHttpErrorMessage } from 'src/app/utils/error-handler';
import { SystemApiService } from 'src/app/services/system.service';
import { of, throwError } from 'rxjs';

describe('UpdateComponent', () => {
  let component: UpdateComponent;
  let fixture: ComponentFixture<UpdateComponent>;

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [UpdateComponent, ModalComponent],
      imports: [CheckboxComponent, ProgressbarComponent, FormsModule],
      providers: [provideHttpClient(), provideToastr()]
    });
    fixture = TestBed.createComponent(UpdateComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('uploads a valid firmware file directly from the update page', () => {
    const api = TestBed.inject(SystemApiService);
    const upload = spyOn(api, 'performOTAUpdate').and.returnValue(of(new HttpResponse({ body: 'OK' })));
    const file = new File([new Uint8Array(64)], 'esp-miner.bin');
    const input = fixture.nativeElement.querySelector('input[accept=".bin"]') as HTMLInputElement;
    const selection = new DataTransfer();
    selection.items.add(file);
    input.files = selection.files;
    input.dispatchEvent(new Event('change'));
    expect(upload).toHaveBeenCalledOnceWith(file);
    expect(component.updateStatus).toBe('success');
    expect(fixture.nativeElement.textContent).not.toContain('Press BOOT');
  });

  it('uploads custom web UI without physical confirmation', () => {
    const api = TestBed.inject(SystemApiService);
    const upload = spyOn(api, 'performWWWOTAUpdate').and.returnValue(of(new HttpResponse({ body: 'OK' })));
    const file = new File([new Uint8Array(64)], 'www.bin');
    component.otaWWWUpdate(file);
    expect(upload).toHaveBeenCalledOnceWith(file);
    expect(component.updateStatus).toBe('success');
  });

  it('shows server rejection rather than a removed unlock instruction', () => {
    const api = TestBed.inject(SystemApiService);
    spyOn(api, 'performOTAUpdate').and.returnValue(throwError(() =>
      new HttpErrorResponse({ status: 403, error: { message: 'Access denied' } })));
    component.otaUpdate(new File([new Uint8Array(64)], 'esp-miner.bin'));
    expect(component.updateStatus).toBe('error');
    expect(component.updateMessage).toBe('Access denied');
  });

  it('keeps only the ordinary confirmation for partition selection', () => {
    const confirm = spyOn(window, 'confirm').and.returnValue(true);
    const switchPartition = spyOn(TestBed.inject(SystemApiService), 'switchBootPartition')
      .and.returnValue(of({ message: 'OK' }));
    component.switchPartition('ota_0');
    expect(confirm).toHaveBeenCalledOnceWith('Set ota_0 as the next boot partition? The device will restart to apply this change.');
    expect(switchPartition).toHaveBeenCalledOnceWith('ota_0');
  });

  describe('getHttpErrorMessage', () => {
    it('should format HttpErrorResponse with status 0 as network error', () => {
      const err = new HttpErrorResponse({ status: 0, statusText: 'Unknown Error' });
      const msg = getHttpErrorMessage(err);
      expect(msg).toBe('Network error or connection lost. The device may have restarted or disconnected.');
    });

    it('should format HttpErrorResponse with string error body', () => {
      const err = new HttpErrorResponse({ status: 500, error: 'Write Error' });
      const msg = getHttpErrorMessage(err);
      expect(msg).toBe('Write Error');
    });

    it('should format HttpErrorResponse with JSON error body containing message', () => {
      const err = new HttpErrorResponse({ status: 500, error: { message: 'Out of flash memory' } });
      const msg = getHttpErrorMessage(err);
      expect(msg).toBe('Out of flash memory');
    });

    it('should format HttpErrorResponse with ProgressEvent error body', () => {
      const progressEvent = new ProgressEvent('error');
      const err = new HttpErrorResponse({ status: 500, error: progressEvent, statusText: 'Server Error' });
      const msg = getHttpErrorMessage(err);
      expect(msg).toBe('Upload failed: network error or connection closed.');
    });

    it('should format generic Error object message', () => {
      const err = new Error('Disk full');
      const msg = getHttpErrorMessage(err);
      expect(msg).toBe('Disk full');
    });

    it('should return string directly', () => {
      const msg = getHttpErrorMessage('Custom direct string error');
      expect(msg).toBe('Custom direct string error');
    });

    it('should return fallback message for null/undefined/other types', () => {
      expect(getHttpErrorMessage(null)).toBe('An unknown error occurred.');
      expect(getHttpErrorMessage(undefined)).toBe('An unknown error occurred.');
      expect(getHttpErrorMessage(123)).toBe('An unknown error occurred.');
    });

    it('should append device URI if provided', () => {
      const err = new HttpErrorResponse({ status: 500, error: 'Write Error' });
      const msg = getHttpErrorMessage(err, '192.168.1.10');
      expect(msg).toBe('Write Error (Device: 192.168.1.10)');
    });
  });
});


