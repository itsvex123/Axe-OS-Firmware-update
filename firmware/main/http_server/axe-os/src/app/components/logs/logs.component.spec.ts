import { provideRouter } from '@angular/router';
import { ANSIPipe } from 'src/app/pipes/ansi.pipe';
import { CommonModule } from '@angular/common';
import { SystemApiService } from 'src/app/services/system.service';
import { provideHttpClient } from '@angular/common/http';
import { TooltipDirective } from '../../directives/tooltip.directive';
import { ReactiveFormsModule } from '@angular/forms';
import { provideToastr } from 'ngx-toastr';
import { LogsComponent } from './logs.component';
import { ComponentFixture, TestBed } from '@angular/core/testing';
import { Subject } from 'rxjs';
import { WebsocketService } from 'src/app/services/web-socket.service';

describe('LogsComponent', () => {
  let component: LogsComponent;
  let fixture: ComponentFixture<LogsComponent>;
  let stream: Subject<string>;

  beforeEach(async () => {
    stream = new Subject<string>();
    await TestBed.configureTestingModule({
      declarations: [LogsComponent],
      imports: [
        CommonModule,
        ReactiveFormsModule,
        TooltipDirective,
        ANSIPipe
      ],
      providers: [
        provideRouter([]),
        provideToastr(),
        provideHttpClient(),
        SystemApiService,
        { provide: WebsocketService, useValue: { ws$: stream } }
      ]
    })
    .compileComponents();
    
    fixture = TestBed.createComponent(LogsComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('splits grouped and partial frames into independent lines', () => {
    stream.next('one\ntwo\npar');
    expect(component.logs.map(log => log.text)).toEqual(['one\n', 'two\n']);
    stream.next('tial\nnext\n');
    expect(component.logs.map(log => log.text)).toEqual(['one\n', 'two\n', 'partial\n', 'next\n']);
  });

  it('uses the current filter per line and bounds displayed rows', () => {
    component.form.get('filter')?.setValue('keep');
    stream.next('skip\n' + 'keep\n'.repeat(260));
    expect(component.logs.length).toBe(256);
    expect(component.logs.every(log => log.text === 'keep\n')).toBeTrue();
  });
});
